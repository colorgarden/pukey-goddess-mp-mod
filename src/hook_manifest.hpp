#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pgmp {

enum class HookId : uint8_t {
    UObject_ProcessEvent = 0,
    SelectGlass_Algorithm,
    GlassHandler_Shuffle,
    Glass_Select_Impl,
    MainGame_execStart,
    MainGame_SetupDrinkDeck,
    MainGame_SelectFamSkill,
    MainGame_NotifyTrickUsed,
    DrinkerStatus_Drink,
    MainGameState_Transition,
    MainGame_AddDrinkToHand,
    MainGame_PlayDrink,
    MainGame_BanDrinkByID,
    MainGame_BlessDrinkByID,
    Progress_execAddSkill,
    Progress_execRemoveSkill,
    MainGame_CancelTrick,
    MainGame_SetSkillSealed,
    MainGame_SetSkillFaceDown,
    Progress_SetCoinInternal,
    MainGame_execPayRuleCost,
    MainGame_execAddRuleGauge,
    MainGame_ResetRuleGauge,
    MainGame_ApplyFamSkillCombo,
    DrinkerStatus_AddAlcohol,
    DrinkerStatus_SetAlcohol,
    DrinkerStatus_SetAlcMax,
    DrinkerStatus_SetTotalTP,
    DrinkerStatus_Bust,
    Progress_AddAlcoholMax,
    Soul_AcquireSoul,
    Soul_ResetRunState,
    Progress_AsyncSaveInternal,
    Progress_DeleteSaveData,
    Progress_SaveSkillToSave,
    Achievement_IsDisabled,
    Count
};

constexpr size_t kPrologueSpecCount = static_cast<size_t>(HookId::Count);

struct PrologueSpec {
    HookId id;
    const char* name;
    uintptr_t rva;
    uint8_t patch_len;
    uint8_t expected[24];
};

extern const std::array<PrologueSpec, kPrologueSpecCount> kPrologueManifest;

const PrologueSpec* find_prologue_spec(HookId id);
const char* hook_id_name(HookId id);

bool verify_prologue_bytes(const PrologueSpec& spec, const uint8_t* actual, size_t avail);
bool preflight_all_prologues(uintptr_t module_base, std::string* fail_reason);

} // namespace pgmp
