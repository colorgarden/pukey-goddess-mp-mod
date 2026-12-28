// allow: SIZE_OK — synthetic UE fixtures covering the full 14-hook card/board domain.
#include "../src/sync_cards.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace pgmp;

namespace {

template <size_t N>
struct UeBuf {
    alignas(16) uint8_t bytes[N]{};

    void* ptr() { return bytes; }
    const void* ptr() const { return bytes; }

    template <typename T>
    void put(size_t offset, const T& value) {
        PGMP_ASSERT(offset + sizeof(T) <= N);
        std::memcpy(bytes + offset, &value, sizeof(T));
    }

    template <typename T>
    T get(size_t offset) const {
        PGMP_ASSERT(offset + sizeof(T) <= N);
        T value{};
        std::memcpy(&value, bytes + offset, sizeof(T));
        return value;
    }
};

template <typename T>
T load_packed(const void* ptr) {
    T value{};
    std::memcpy(&value, ptr, sizeof(T));
    return value;
}

template <size_t N>
void set_void_array(UeBuf<N>& buf, size_t offset, void** slots, int32_t num) {
    ue::TArray<void*> arr{};
    arr.Data = slots;
    arr.Num = num;
    arr.Max = num;
    buf.template put<ue::TArray<void*>>(offset, arr);
}

template <size_t N>
void set_i32_array(UeBuf<N>& buf, size_t offset, int32_t* slots, int32_t num) {
    ue::TArray<int32_t> arr{};
    arr.Data = slots;
    arr.Num = num;
    arr.Max = num;
    buf.template put<ue::TArray<int32_t>>(offset, arr);
}

template <size_t N>
void init_drink(UeBuf<N>& drink, int32_t id, int32_t alcohol) {
    drink.template put<int32_t>(ue::off::DrinkData_DrinkID, id);
    drink.template put<int32_t>(ue::off::DrinkData_Alcohol, alcohol);
}

template <size_t N>
void init_glass(UeBuf<N>& glass, void* drink_asset, float multiplier, uint8_t flags) {
    glass.template put<void*>(ue::off::Glass_DrinkData, drink_asset);
    glass.template put<float>(ue::off::Glass_EffectToDrink, multiplier);
    glass.template put<uint8_t>(ue::off::Glass_bIsOpenedToPlayer, (flags & 1u) != 0 ? 1u : 0u);
    glass.template put<uint8_t>(ue::off::Glass_bIsKnownToPlayer, (flags & 2u) != 0 ? 1u : 0u);
    glass.template put<uint8_t>(ue::off::Glass_bIsKnownToBartender, (flags & 4u) != 0 ? 1u : 0u);
    glass.template put<void*>(ue::off::Glass_SelectedBy, nullptr);
}

template <size_t NS, size_t NA>
void init_skill(UeBuf<NS>& item, UeBuf<NA>& asset, int32_t id) {
    asset.template put<int32_t>(ue::off::SkillData_SkillItemID, id);
    item.template put<void*>(ue::off::SkillItem_DataAsset, asset.ptr());
}

GlassSlotEntry make_slot(int32_t drink_id, int32_t alcohol, float multiplier, uint8_t flags) {
    GlassSlotEntry slot{};
    slot.drink_id = drink_id;
    slot.alcohol = alcohol;
    slot.multiplier = multiplier;
    slot.flags = flags;
    return slot;
}

struct SentMessage {
    MsgType type;
    std::vector<uint8_t> payload;
};

class FakeTransport : public ISyncTransport {
public:
    bool connected = true;
    Role role_value = Role::Host;
    uint32_t seed = 0x10u;
    std::vector<SentMessage> sent;

    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        if (!connected) return false;
        SentMessage m{type, {}};
        if (len > 0 && payload != nullptr) {
            const auto* bytes = static_cast<const uint8_t*>(payload);
            m.payload.assign(bytes, bytes + len);
        }
        sent.push_back(std::move(m));
        return true;
    }

    bool is_connected() const override { return connected; }
    Role role() const override { return role_value; }
    uint32_t session_seed() const override { return seed; }

    size_t count(MsgType type) const {
        return static_cast<size_t>(std::count_if(
            sent.begin(), sent.end(), [type](const SentMessage& m) { return m.type == type; }));
    }

    template <typename T>
    bool decode_last(MsgType type, T& out) const {
        for (auto it = sent.rbegin(); it != sent.rend(); ++it) {
            if (it->type != type) continue;
            return decode_payload(it->payload.data(), it->payload.size(), out);
        }
        return false;
    }
};

void reset_context() {
    GameContext& ctx = GameContext::instance();
    ctx.drain_game_thread_commands();
    ctx.set_test_mode(true);
    ctx.set_module_base(0);
    ctx.clear_asset_caches();
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
    PGMP_ASSERT(!is_remote_apply_active());
}

DecodedPacket make_packet(MsgType type, const std::vector<uint8_t>& payload) {
    DecodedPacket pkt{};
    pkt.type = type;
    pkt.seq = 1;
    pkt.payload = payload;
    return pkt;
}

void test_deck_sync() {
    reset_context();
    FakeTransport transport;
    SyncCards cards(&transport);

    UeBuf<0x400> mgs;
    UeBuf<0x80> d1, d2, d3, d4;
    init_drink(d1, 101, 10);
    init_drink(d2, 102, 20);
    init_drink(d3, 103, 30);
    init_drink(d4, 104, 40);
    void* slots[4] = {d1.ptr(), d2.ptr(), d3.ptr(), d4.ptr()};
    set_void_array(mgs, ue::off::MGS_DrinkDeck, slots, 4);
    mgs.put<int32_t>(ue::off::MGS_CurrentTurn, 5);
    GameContext::instance().set_live_pointers(mgs.ptr(), nullptr, nullptr, nullptr);

    MsgDeckSync captured = cards.capture_deck_state(mgs.ptr());
    PGMP_ASSERT_EQ(captured.turn, 5);
    PGMP_ASSERT(captured.deck_drink_ids == std::vector<int32_t>({101, 102, 103, 104}));

    MsgDeckSync remote{};
    remote.turn = 6;
    remote.deck_drink_ids = {104, 102, 101, 103};
    remote.discard_drink_ids = {201, 202};
    PGMP_ASSERT(cards.apply_deck_sync(mgs.ptr(), remote));
    auto deck = mgs.get<ue::TArray<void*>>(ue::off::MGS_DrinkDeck);
    PGMP_ASSERT(deck.Data == slots);
    PGMP_ASSERT_EQ(deck.Num, 4);
    PGMP_ASSERT(deck.Data[0] == d4.ptr());
    PGMP_ASSERT(deck.Data[1] == d2.ptr());
    PGMP_ASSERT(deck.Data[2] == d1.ptr());
    PGMP_ASSERT(deck.Data[3] == d3.ptr());
    PGMP_ASSERT(transport.sent.empty());
    captured = cards.capture_deck_state(mgs.ptr());
    PGMP_ASSERT(captured.discard_drink_ids == remote.discard_drink_ids);

    MsgDeckSync longer = remote;
    longer.deck_drink_ids = {103, 101, 102, 104, 999, 998};
    PGMP_ASSERT(cards.apply_deck_sync(mgs.ptr(), longer));
    deck = mgs.get<ue::TArray<void*>>(ue::off::MGS_DrinkDeck);
    PGMP_ASSERT(deck.Data == slots);
    PGMP_ASSERT_EQ(deck.Num, 4);
    PGMP_ASSERT(deck.Data[0] == d3.ptr());
    PGMP_ASSERT(deck.Data[1] == d1.ptr());
    PGMP_ASSERT(deck.Data[2] == d2.ptr());
    PGMP_ASSERT(deck.Data[3] == d4.ptr());

    CanonicalMatchState state{};
    const DecodedPacket pkt =
        make_packet(MsgType::DeckSync, encode_payload(remote));
    PGMP_ASSERT(cards.handle_packet(pkt, state));
    PGMP_ASSERT(state.deck.turn == 6);
    PGMP_ASSERT(state.deck.deck_drink_ids == remote.deck_drink_ids);
    PGMP_ASSERT(state.deck.discard_drink_ids == remote.discard_drink_ids);
    PGMP_ASSERT_EQ(GameContext::instance().pending_game_thread_commands(), 1u);
    GameContext::instance().drain_game_thread_commands();
    deck = mgs.get<ue::TArray<void*>>(ue::off::MGS_DrinkDeck);
    PGMP_ASSERT(deck.Data == slots);
    PGMP_ASSERT(deck.Data[0] == d4.ptr());
    PGMP_ASSERT(deck.Data[3] == d3.ptr());
}

void test_board_sync_and_remote_apply() {
    reset_context();
    FakeTransport transport;
    transport.role_value = Role::Host;
    transport.seed = 0x10u;
    SyncCards cards(&transport);

    UeBuf<0x800> mgs;
    UeBuf<0x400> glass_handler;
    UeBuf<0x340> g0, g1, g2;
    UeBuf<0x80> d1, d2, d3;
    init_drink(d1, 301, 11);
    init_drink(d2, 302, 22);
    init_drink(d3, 303, 33);
    init_glass(g0, d1.ptr(), 1.5f, 1);
    init_glass(g1, d2.ptr(), 2.0f, 2);
    init_glass(g2, d3.ptr(), 0.75f, 4);
    void* slots[3] = {g0.ptr(), g1.ptr(), g2.ptr()};
    set_void_array(glass_handler, ue::off::GPH_GlassesOnBoard, slots, 3);
    mgs.put<int32_t>(ue::off::MGS_CurrentTurn, 7);
    mgs.put<int32_t>(ue::off::MGS_CurrentPhase, 2);
    GameContext::instance().set_live_pointers(mgs.ptr(), nullptr, nullptr, glass_handler.ptr());

    PGMP_ASSERT(cards.on_local_shuffle(glass_handler.ptr()));
    MsgBoardSync sent_board{};
    PGMP_ASSERT(transport.decode_last(MsgType::BoardSync, sent_board));
    PGMP_ASSERT_EQ(static_cast<int32_t>(sent_board.turn), 7);
    PGMP_ASSERT_EQ(sent_board.phase, 2);
    PGMP_ASSERT_EQ(static_cast<int32_t>(sent_board.glass_count), 3);
    PGMP_ASSERT_EQ(static_cast<int32_t>(sent_board.reason), 0);
    PGMP_ASSERT_EQ(load_packed<int32_t>(&sent_board.glasses[0].drink_id), 301);
    PGMP_ASSERT_EQ(load_packed<int32_t>(&sent_board.glasses[1].drink_id), 302);
    PGMP_ASSERT_EQ(load_packed<int32_t>(&sent_board.glasses[2].drink_id), 303);
    PGMP_ASSERT_EQ(load_packed<int32_t>(&sent_board.glasses[0].alcohol), 11);
    PGMP_ASSERT_EQ(load_packed<float>(&sent_board.glasses[1].multiplier), 2.0f);
    PGMP_ASSERT_EQ(load_packed<uint8_t>(&sent_board.glasses[0].flags), 1);
    PGMP_ASSERT_EQ(load_packed<uint8_t>(&sent_board.glasses[1].flags), 2);
    PGMP_ASSERT_EQ(load_packed<uint8_t>(&sent_board.glasses[2].flags), 4);
    MsgCoinFlip sent_coin{};
    PGMP_ASSERT(transport.decode_last(MsgType::CoinFlip, sent_coin));
    PGMP_ASSERT_EQ(static_cast<int32_t>(sent_coin.turn), 7);
    PGMP_ASSERT_EQ(mgs.get<uint8_t>(ue::off::MGS_bWonCoinFlip),
                   static_cast<uint8_t>((0x10u + 7u) & 1u));

    transport.sent.clear();
    MsgBoardSync remote{};
    remote.turn = 9;
    remote.phase = 3;
    remote.glass_count = 3;
    remote.reason = 1;
    remote.glasses[0] = make_slot(303, 33, 2.5f, 7);
    remote.glasses[1] = make_slot(302, 22, 0.5f, 3);
    remote.glasses[2] = make_slot(301, 11, 1.25f, 0);
    PGMP_ASSERT(cards.apply_board_sync(glass_handler.ptr(), remote));
    PGMP_ASSERT(transport.sent.empty());
    PGMP_ASSERT(!is_remote_apply_active());
    auto glasses = glass_handler.get<ue::TArray<void*>>(ue::off::GPH_GlassesOnBoard);
    PGMP_ASSERT(glasses.Data == slots);
    PGMP_ASSERT_EQ(glasses.Num, 3);
    PGMP_ASSERT(g0.get<void*>(ue::off::Glass_DrinkData) == d3.ptr());
    PGMP_ASSERT(g1.get<void*>(ue::off::Glass_DrinkData) == d2.ptr());
    PGMP_ASSERT(g2.get<void*>(ue::off::Glass_DrinkData) == d1.ptr());
    PGMP_ASSERT_EQ(g0.get<float>(ue::off::Glass_EffectToDrink), 2.5f);
    PGMP_ASSERT_EQ(g1.get<float>(ue::off::Glass_EffectToDrink), 0.5f);
    PGMP_ASSERT_EQ(g2.get<float>(ue::off::Glass_EffectToDrink), 1.25f);
    PGMP_ASSERT_EQ(static_cast<int32_t>(g0.get<uint8_t>(ue::off::Glass_bIsOpenedToPlayer)), 1);
    PGMP_ASSERT_EQ(static_cast<int32_t>(g1.get<uint8_t>(ue::off::Glass_bIsKnownToPlayer)), 1);
    PGMP_ASSERT_EQ(static_cast<int32_t>(g2.get<uint8_t>(ue::off::Glass_bIsKnownToBartender)), 0);

    CanonicalMatchState state{};
    const DecodedPacket pkt =
        make_packet(MsgType::BoardSync, encode_payload(remote));
    PGMP_ASSERT(cards.handle_packet(pkt, state));
    PGMP_ASSERT_EQ(state.board.turn, 9);
    PGMP_ASSERT_EQ(state.board.phase, 3);
    PGMP_ASSERT_EQ(static_cast<int32_t>(state.board.glass_count), 3);
    PGMP_ASSERT_EQ(static_cast<int32_t>(state.board.reason), 1);
    PGMP_ASSERT_EQ(load_packed<int32_t>(&state.board.glasses[0].drink_id), 303);
    PGMP_ASSERT_EQ(load_packed<int32_t>(&state.board.glasses[2].drink_id), 301);
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT(g0.get<void*>(ue::off::Glass_DrinkData) == d3.ptr());
    PGMP_ASSERT(g2.get<void*>(ue::off::Glass_DrinkData) == d1.ptr());
    PGMP_ASSERT(transport.sent.empty());
}

void test_remote_glass_pick() {
    reset_context();
    FakeTransport transport;
    SyncCards cards(&transport);

    UeBuf<0x400> glass_handler;
    UeBuf<0x340> g0, g1, g2;
    UeBuf<0x80> d1, d2, d3;
    UeBuf<0x20> bartender, other;
    init_drink(d1, 101, 10);
    init_drink(d2, 102, 20);
    init_drink(d3, 103, 30);
    init_glass(g0, d1.ptr(), 1.0f, 0);
    init_glass(g1, d2.ptr(), 1.0f, 0);
    init_glass(g2, d3.ptr(), 1.0f, 0);
    void* slots[3] = {g0.ptr(), g1.ptr(), g2.ptr()};
    set_void_array(glass_handler, ue::off::GPH_GlassesOnBoard, slots, 3);

    MsgGlassSelect sel{};
    sel.turn = 3;
    sel.glass_index = 1;
    sel.drink_id = 102;
    sel.seq_in_turn = 0;
    CanonicalMatchState state{};
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::GlassSelect, encode_payload(sel)), state));
    void* picked = cards.consume_remote_glass_pick(glass_handler.ptr(), bartender.ptr(), 50,
                                                   []() { return true; });
    PGMP_ASSERT(picked == g1.ptr());

    g0.put<void*>(ue::off::Glass_SelectedBy, other.ptr());
    MsgGlassSelect conflict{};
    conflict.turn = 3;
    conflict.glass_index = 0;
    conflict.drink_id = 103;
    conflict.seq_in_turn = 1;
    cards.enqueue_remote_glass_pick(conflict);
    picked = cards.consume_remote_glass_pick(glass_handler.ptr(), bartender.ptr(), 50,
                                             []() { return true; });
    PGMP_ASSERT(picked == g2.ptr());

    MsgGlassSelect fallback{};
    fallback.turn = 3;
    fallback.glass_index = 99;
    fallback.drink_id = 102;
    fallback.seq_in_turn = 2;
    cards.enqueue_remote_glass_pick(fallback);
    picked = cards.consume_remote_glass_pick(glass_handler.ptr(), bartender.ptr(), 50,
                                             []() { return true; });
    PGMP_ASSERT(picked == g1.ptr());

    g0.put<void*>(ue::off::Glass_SelectedBy, bartender.ptr());
    MsgGlassSelect slot_match{};
    slot_match.turn = 3;
    slot_match.glass_index = 0;
    slot_match.drink_id = 999;
    slot_match.seq_in_turn = 3;
    cards.enqueue_remote_glass_pick(slot_match);
    picked = cards.consume_remote_glass_pick(glass_handler.ptr(), bartender.ptr(), 50,
                                             []() { return true; });
    PGMP_ASSERT(picked == g0.ptr());

    picked = cards.consume_remote_glass_pick(glass_handler.ptr(), bartender.ptr(), 5,
                                             []() { return true; });
    PGMP_ASSERT(picked == nullptr);

    const auto start = std::chrono::steady_clock::now();
    picked = cards.consume_remote_glass_pick(glass_handler.ptr(), bartender.ptr(), 2000,
                                             []() { return false; });
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    PGMP_ASSERT(picked == nullptr);
    PGMP_ASSERT(elapsed < 1000);

    MsgGlassSelect pumped{};
    pumped.turn = 3;
    pumped.glass_index = 1;
    pumped.drink_id = 102;
    pumped.seq_in_turn = 4;
    picked = cards.consume_remote_glass_pick(
        glass_handler.ptr(), bartender.ptr(), 1000, [&]() {
            cards.enqueue_remote_glass_pick(pumped);
            return false;
        });
    PGMP_ASSERT(picked == g1.ptr());
}

void test_drinks_played_and_mutated() {
    reset_context();
    FakeTransport transport;
    SyncCards cards(&transport);

    UeBuf<0x800> mgs;
    UeBuf<0x80> d1, d2, d3;
    init_drink(d1, 101, 10);
    init_drink(d2, 102, 20);
    init_drink(d3, 103, 30);
    void* hand_slots[3] = {d1.ptr(), d2.ptr(), d3.ptr()};
    set_void_array(mgs, ue::off::MGS_PlayerDrinkHand, hand_slots, 3);
    mgs.put<int32_t>(ue::off::MGS_CurrentTurn, 4);
    GameContext::instance().set_live_pointers(mgs.ptr(), nullptr, nullptr, nullptr);

    PGMP_ASSERT(cards.on_local_drink_played(mgs.ptr(), 102));
    MsgDrinkPlayed played{};
    PGMP_ASSERT(transport.decode_last(MsgType::DrinkPlayed, played));
    PGMP_ASSERT_EQ(played.turn, 4);
    PGMP_ASSERT_EQ(played.drink_id, 102);

    CanonicalMatchState state{};
    state.inventory.drink_hand_ids = {101, 102, 103};
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::DrinkPlayed, encode_payload(played)), state));
    PGMP_ASSERT(state.inventory.drink_hand_ids ==
                std::vector<int32_t>({101, 103}));
    GameContext::instance().drain_game_thread_commands();
    auto hand = mgs.get<ue::TArray<void*>>(ue::off::MGS_PlayerDrinkHand);
    PGMP_ASSERT(hand.Data == hand_slots);
    PGMP_ASSERT_EQ(hand.Num, 2);
    PGMP_ASSERT(hand.Data[0] == d1.ptr());
    PGMP_ASSERT(hand.Data[1] == d3.ptr());

    hand_slots[0] = d1.ptr();
    hand_slots[1] = d2.ptr();
    hand_slots[2] = d3.ptr();
    set_void_array(mgs, ue::off::MGS_PlayerDrinkHand, hand_slots, 3);
    transport.sent.clear();
    PGMP_ASSERT(cards.on_local_drink_added_to_hand(mgs.ptr(), d2.ptr()));
    MsgCardInventorySync inventory{};
    PGMP_ASSERT(transport.decode_last(MsgType::CardInventorySync, inventory));
    PGMP_ASSERT(inventory.drink_hand_ids == std::vector<int32_t>({101, 102, 103}));
    PGMP_ASSERT(GameContext::instance().find_drink(102) == d2.ptr());

    transport.sent.clear();
    PGMP_ASSERT(cards.on_local_drink_ban_or_bless(mgs.ptr(), 101, false));
    MsgDeckMutation mutation{};
    PGMP_ASSERT(transport.decode_last(MsgType::DeckMutation, mutation));
    PGMP_ASSERT_EQ(mutation.turn, 4);
    PGMP_ASSERT_EQ(mutation.drink_id, 101);
    PGMP_ASSERT_EQ(static_cast<int32_t>(mutation.is_bless), 0);
    PGMP_ASSERT(cards.is_drink_banned(101));
    PGMP_ASSERT(!cards.is_drink_blessed(101));

    state.deck.deck_drink_ids = {101, 102};
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::DeckMutation, encode_payload(mutation)), state));
    PGMP_ASSERT(state.deck.deck_drink_ids == std::vector<int32_t>({102}));
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT(cards.is_drink_banned(101));

    transport.sent.clear();
    PGMP_ASSERT(cards.on_local_drink_ban_or_bless(mgs.ptr(), 101, true));
    MsgDeckMutation bless{};
    PGMP_ASSERT(transport.decode_last(MsgType::DeckMutation, bless));
    PGMP_ASSERT_EQ(static_cast<int32_t>(bless.is_bless), 1);
    PGMP_ASSERT(cards.is_drink_blessed(101));
    PGMP_ASSERT(!cards.is_drink_banned(101));
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::DeckMutation, encode_payload(bless)), state));
    PGMP_ASSERT(state.deck.deck_drink_ids == std::vector<int32_t>({102, 101}));
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT(cards.is_drink_blessed(101));
}

void test_inventory_flags_and_tricks() {
    reset_context();
    FakeTransport transport;
    SyncCards cards(&transport);

    UeBuf<0x800> mgs;
    UeBuf<0x500> progress;
    UeBuf<0x80> d1, d2;
    init_drink(d1, 101, 10);
    init_drink(d2, 102, 20);
    void* hand_slots[2] = {d1.ptr(), d2.ptr()};
    set_void_array(mgs, ue::off::MGS_PlayerDrinkHand, hand_slots, 2);
    mgs.put<int32_t>(ue::off::MGS_CurrentTurn, 9);

    UeBuf<0x320> s1, s2, s3;
    UeBuf<0x80> a1, a2, a3;
    init_skill(s1, a1, 501);
    init_skill(s2, a2, 502);
    init_skill(s3, a3, 601);
    void* skill_slots[2] = {s1.ptr(), s2.ptr()};
    set_void_array(progress, ue::off::Progress_CurrentSkillItems, skill_slots, 2);
    int32_t ranks[2] = {1, 3};
    set_i32_array(progress, ue::off::Progress_SkillItemRanks, ranks, 2);
    GameContext::instance().set_live_pointers(mgs.ptr(), progress.ptr(), nullptr, nullptr);

    MsgCardInventorySync captured = cards.capture_inventory_state(mgs.ptr(), progress.ptr());
    PGMP_ASSERT_EQ(captured.turn, 9);
    PGMP_ASSERT(captured.equipped_skill_ids == std::vector<int32_t>({501, 502}));
    PGMP_ASSERT(captured.equipped_ranks == std::vector<int32_t>({1, 3}));
    PGMP_ASSERT(captured.drink_hand_ids == std::vector<int32_t>({101, 102}));
    PGMP_ASSERT(GameContext::instance().find_skill(501) == s1.ptr());

    MsgCardInventorySync remote{};
    remote.turn = 9;
    remote.equipped_skill_ids = {502, 501};
    remote.equipped_ranks = {4, 2};
    remote.drink_hand_ids = {102, 101};
    PGMP_ASSERT(cards.apply_card_inventory_sync(mgs.ptr(), progress.ptr(), remote));
    PGMP_ASSERT(transport.sent.empty());
    auto skills = progress.get<ue::TArray<void*>>(ue::off::Progress_CurrentSkillItems);
    PGMP_ASSERT(skills.Data == skill_slots);
    PGMP_ASSERT_EQ(skills.Num, 2);
    PGMP_ASSERT(skills.Data[0] == s2.ptr());
    PGMP_ASSERT(skills.Data[1] == s1.ptr());
    auto rank_arr = progress.get<ue::TArray<int32_t>>(ue::off::Progress_SkillItemRanks);
    PGMP_ASSERT(rank_arr.Data == ranks);
    PGMP_ASSERT_EQ(rank_arr.Num, 2);
    PGMP_ASSERT_EQ(ranks[0], 4);
    PGMP_ASSERT_EQ(ranks[1], 2);
    auto hand = mgs.get<ue::TArray<void*>>(ue::off::MGS_PlayerDrinkHand);
    PGMP_ASSERT(hand.Data == hand_slots);
    PGMP_ASSERT(hand.Data[0] == d2.ptr());
    PGMP_ASSERT(hand.Data[1] == d1.ptr());

    MsgCardInventorySync longer = remote;
    longer.equipped_skill_ids = {501, 502, 501, 502};
    longer.equipped_ranks = {1, 2, 3, 4};
    longer.drink_hand_ids = {101, 102, 101, 102};
    PGMP_ASSERT(cards.apply_card_inventory_sync(mgs.ptr(), progress.ptr(), longer));
    skills = progress.get<ue::TArray<void*>>(ue::off::Progress_CurrentSkillItems);
    rank_arr = progress.get<ue::TArray<int32_t>>(ue::off::Progress_SkillItemRanks);
    hand = mgs.get<ue::TArray<void*>>(ue::off::MGS_PlayerDrinkHand);
    PGMP_ASSERT_EQ(skills.Num, 2);
    PGMP_ASSERT_EQ(rank_arr.Num, 2);
    PGMP_ASSERT_EQ(hand.Num, 2);
    PGMP_ASSERT(skills.Data[0] == s1.ptr());
    PGMP_ASSERT_EQ(ranks[0], 1);
    PGMP_ASSERT(hand.Data[0] == d1.ptr());

    PGMP_ASSERT(cards.on_local_card_flags_changed(mgs.ptr(), 501, true, false));
    MsgCardStateSync flags{};
    PGMP_ASSERT(transport.decode_last(MsgType::CardStateSync, flags));
    PGMP_ASSERT(flags.sealed_skill_ids == std::vector<int32_t>({501}));
    PGMP_ASSERT(flags.face_down_skill_ids.empty());
    PGMP_ASSERT(cards.on_local_card_flags_changed(mgs.ptr(), 502, false, true));
    PGMP_ASSERT(transport.decode_last(MsgType::CardStateSync, flags));
    PGMP_ASSERT(flags.sealed_skill_ids == std::vector<int32_t>({501}));
    PGMP_ASSERT(flags.face_down_skill_ids == std::vector<int32_t>({502}));
    PGMP_ASSERT(cards.is_skill_sealed(501));
    PGMP_ASSERT(cards.is_skill_face_down(502));

    transport.sent.clear();
    MsgCardStateSync remote_flags{};
    remote_flags.turn = 9;
    remote_flags.sealed_skill_ids = {502};
    remote_flags.face_down_skill_ids = {501, 502};
    CanonicalMatchState state{};
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::CardStateSync, encode_payload(remote_flags)), state));
    PGMP_ASSERT(state.inventory.sealed_skill_ids == std::vector<int32_t>({502}));
    PGMP_ASSERT(state.inventory.face_down_skill_ids == std::vector<int32_t>({501, 502}));
    GameContext::instance().drain_game_thread_commands();
    MsgCardStateSync captured_flags = cards.capture_card_state();
    PGMP_ASSERT(captured_flags.sealed_skill_ids == std::vector<int32_t>({502}));
    PGMP_ASSERT(captured_flags.face_down_skill_ids == std::vector<int32_t>({501, 502}));
    PGMP_ASSERT(!cards.is_skill_sealed(501));
    PGMP_ASSERT(cards.is_skill_sealed(502));
    PGMP_ASSERT(cards.is_skill_face_down(501));

    transport.sent.clear();
    PGMP_ASSERT(cards.on_local_trick_used(mgs.ptr(), s1.ptr(), 1));
    MsgTrickUsed trick_used{};
    PGMP_ASSERT(transport.decode_last(MsgType::TrickUsed, trick_used));
    PGMP_ASSERT_EQ(trick_used.turn, 9);
    PGMP_ASSERT_EQ(trick_used.skill_item_id, 501);
    PGMP_ASSERT_EQ(trick_used.target_glass_index, 1);
    PGMP_ASSERT(cards.is_trick_active(501));

    transport.sent.clear();
    MsgTrickUsed remote_trick{};
    remote_trick.turn = 9;
    remote_trick.skill_item_id = 502;
    remote_trick.target_glass_index = 1;
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::TrickUsed, encode_payload(remote_trick)), state));
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT(cards.is_trick_active(501));
    PGMP_ASSERT(cards.is_trick_active(502));
    PGMP_ASSERT(cards.active_trick_ids() == std::vector<int32_t>({501, 502}));

    PGMP_ASSERT(cards.on_local_trick_canceled(mgs.ptr(), 501, 7));
    MsgTrickCanceled canceled{};
    PGMP_ASSERT(transport.decode_last(MsgType::TrickCanceled, canceled));
    PGMP_ASSERT_EQ(canceled.turn, 9);
    PGMP_ASSERT_EQ(canceled.skill_item_id, 501);
    PGMP_ASSERT_EQ(canceled.reason, 7u);
    PGMP_ASSERT(!cards.is_trick_active(501));
    PGMP_ASSERT(cards.is_trick_active(502));

    transport.sent.clear();
    MsgTrickCanceled remote_cancel{};
    remote_cancel.turn = 9;
    remote_cancel.skill_item_id = 502;
    remote_cancel.reason = 3;
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::TrickCanceled, encode_payload(remote_cancel)), state));
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT(cards.active_trick_ids().empty());

    transport.sent.clear();
    PGMP_ASSERT(cards.on_local_skill_inventory_changed(mgs.ptr(), progress.ptr()));
    MsgCardInventorySync sent_inv{};
    PGMP_ASSERT(transport.decode_last(MsgType::CardInventorySync, sent_inv));
    PGMP_ASSERT(sent_inv.equipped_skill_ids == std::vector<int32_t>({501, 502}));
    PGMP_ASSERT(sent_inv.equipped_ranks == std::vector<int32_t>({1, 2}));
    PGMP_ASSERT(sent_inv.drink_hand_ids == std::vector<int32_t>({101, 102}));

    transport.role_value = Role::Client;
    MsgCoinFlip coin{};
    coin.turn = 9;
    coin.host_won_coin = 1;
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::CoinFlip, encode_payload(coin)), state));
    PGMP_ASSERT_EQ(static_cast<int32_t>(state.coin_flip_host_won), 1);
    PGMP_ASSERT_EQ(static_cast<int32_t>(state.host_goes_first), 1);
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT_EQ(static_cast<int32_t>(mgs.get<uint8_t>(ue::off::MGS_bWonCoinFlip)), 0);
    transport.role_value = Role::Host;
    PGMP_ASSERT(cards.handle_packet(
        make_packet(MsgType::CoinFlip, encode_payload(coin)), state));
    GameContext::instance().drain_game_thread_commands();
    PGMP_ASSERT_EQ(static_cast<int32_t>(mgs.get<uint8_t>(ue::off::MGS_bWonCoinFlip)), 1);
}

void test_emitters_suppressed_during_remote_apply() {
    reset_context();
    FakeTransport transport;
    SyncCards cards(&transport);

    UeBuf<0x800> mgs;
    UeBuf<0x500> progress;
    UeBuf<0x400> glass_handler;
    UeBuf<0x340> glass;
    UeBuf<0x80> drink;
    UeBuf<0x320> skill_item;
    UeBuf<0x80> skill_asset;
    UeBuf<0x20> player;

    init_drink(drink, 101, 10);
    init_glass(glass, drink.ptr(), 1.0f, 0);
    init_skill(skill_item, skill_asset, 501);
    void* glass_slots[1] = {glass.ptr()};
    set_void_array(glass_handler, ue::off::GPH_GlassesOnBoard, glass_slots, 1);
    void* hand_slots[1] = {drink.ptr()};
    set_void_array(mgs, ue::off::MGS_PlayerDrinkHand, hand_slots, 1);
    void* skill_slots[1] = {skill_item.ptr()};
    set_void_array(progress, ue::off::Progress_CurrentSkillItems, skill_slots, 1);
    int32_t ranks[1] = {2};
    set_i32_array(progress, ue::off::Progress_SkillItemRanks, ranks, 1);
    mgs.put<int32_t>(ue::off::MGS_CurrentTurn, 11);
    mgs.put<void*>(ue::off::MGS_Player, player.ptr());
    mgs.put<void*>(ue::off::MGS_GlassHandler, glass_handler.ptr());
    GameContext::instance().set_live_pointers(mgs.ptr(), progress.ptr(), nullptr,
                                               glass_handler.ptr());

    {
        RemoteApplyGuard guard;
        PGMP_ASSERT(!cards.on_local_deck_setup(mgs.ptr()));
        PGMP_ASSERT(!cards.on_local_shuffle(glass_handler.ptr()));
        PGMP_ASSERT(!cards.on_local_glass_selected(glass.ptr(), player.ptr()));
        PGMP_ASSERT(!cards.on_local_drink_added_to_hand(mgs.ptr(), drink.ptr()));
        PGMP_ASSERT(!cards.on_local_drink_played(mgs.ptr(), 101));
        PGMP_ASSERT(!cards.on_local_drink_ban_or_bless(mgs.ptr(), 101, false));
        PGMP_ASSERT(!cards.on_local_skill_inventory_changed(mgs.ptr(), progress.ptr()));
        PGMP_ASSERT(!cards.on_local_trick_used(mgs.ptr(), skill_item.ptr(), 0));
        PGMP_ASSERT(!cards.on_local_trick_canceled(mgs.ptr(), 501, 0));
        PGMP_ASSERT(!cards.on_local_card_flags_changed(mgs.ptr(), 501, true, false));
    }
    PGMP_ASSERT(transport.sent.empty());
    PGMP_ASSERT(!cards.is_drink_banned(101));
    PGMP_ASSERT(cards.active_trick_ids().empty());
    PGMP_ASSERT(!cards.is_skill_sealed(501));

    PGMP_ASSERT(cards.on_local_glass_selected(glass.ptr(), player.ptr()));
    MsgGlassSelect selection{};
    PGMP_ASSERT(transport.decode_last(MsgType::GlassSelect, selection));
    PGMP_ASSERT_EQ(selection.turn, 11);
    PGMP_ASSERT_EQ(selection.glass_index, 0);
    PGMP_ASSERT_EQ(selection.drink_id, 101);
    PGMP_ASSERT_EQ(selection.seq_in_turn, 0);
    PGMP_ASSERT(cards.on_local_glass_selected(glass.ptr(), player.ptr()));
    PGMP_ASSERT(transport.decode_last(MsgType::GlassSelect, selection));
    PGMP_ASSERT_EQ(selection.seq_in_turn, 1);
}

void test_register_hooks() {
    reset_context();
    HookRegistry registry(0);
    SyncCards cards;
    PGMP_ASSERT(cards.register_hooks(registry, 0));
    PGMP_ASSERT_EQ(registry.hook_count(), static_cast<size_t>(14));
}

} // namespace

void run_sync_cards_tests() {
    test_deck_sync();
    test_board_sync_and_remote_apply();
    test_remote_glass_pick();
    test_drinks_played_and_mutated();
    test_inventory_flags_and_tricks();
    test_emitters_suppressed_during_remote_apply();
    test_register_hooks();
    std::printf("[PASS] sync_cards tests\n");
}
