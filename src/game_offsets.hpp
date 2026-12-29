#pragma once

#include <cstddef>
#include <cstdint>

namespace ue {

constexpr uint32_t PE_EXPECTED_TIMESTAMP  = 0x8ED99CFFu;
constexpr uint32_t PE_EXPECTED_IMAGE_SIZE = 0x093DE000u;

namespace rva {
    // Core UE5 globals
    constexpr uintptr_t GUObjectArray_Objects     = 0x0891BB00; // FUObjectItem** (chunked 65536 per chunk)
    constexpr uintptr_t GUObjectArray_NumElements = 0x0891BB08; // int32

    // Core UE5 methods
    constexpr uintptr_t UObject_ProcessEvent      = 0x02407460; // vtable +0x250

    // /Script/Bacchus verified C++ function RVAs
    constexpr uintptr_t SelectGlass_Algorithm     = 0x04D9CEE0;
    constexpr uintptr_t GlassHandler_Shuffle      = 0x04DC6C00;
    constexpr uintptr_t GlassHandler_GetDispIdx   = 0x04DC6000;
    constexpr uintptr_t GlassHandler_GetCenter    = 0x04DC6080;
    constexpr uintptr_t GlassHandler_GetLeft      = 0x04DC6180;
    constexpr uintptr_t GlassHandler_GetRight     = 0x04DC63E0;
    constexpr uintptr_t GlassHandler_TakeSelected = 0x04DC7250;
    constexpr uintptr_t Glass_Select_Impl         = 0x04DC4B80;
    constexpr uintptr_t Glass_CloseFromPlayer     = 0x04DC4810;

    constexpr uintptr_t MainGame_execStart        = 0x04D2A4B0;
    constexpr uintptr_t MainGame_End              = 0x04DEFC00;
    constexpr uintptr_t MainGame_SetupDrinkDeck   = 0x04DF7710;
    constexpr uintptr_t MainGame_TakeDrink        = 0x04DF8BF0;
    constexpr uintptr_t MainGame_PlayDrink        = 0x04DF4170;
    constexpr uintptr_t MainGame_AddGlassToBoard  = 0x04DEB190;
    constexpr uintptr_t MainGame_SelectFamSkill   = 0x04DF6C00;
    constexpr uintptr_t MainGame_ApplyFamSkill    = 0x04DEB9C0;
    constexpr uintptr_t MainGame_NotifyTrickUsed  = 0x04DF2BB0;

    constexpr uintptr_t DrinkerStatus_Drink       = 0x04DA9A40;
    constexpr uintptr_t DrinkerStatus_SetAlcohol  = 0x04DAB010;
    constexpr uintptr_t DrinkerStatus_AddAlcohol  = 0x04DA9700;
    constexpr uintptr_t DrinkerStatus_SetAlcMax   = 0x04DAAFA0;
    constexpr uintptr_t DrinkerSkill_Activate     = 0x04DA8760;

    constexpr uintptr_t MainGameState_Transition  = 0x04E03940;

    // Wave 1 / F2 verified hook targets
    constexpr uintptr_t MainGame_AddDrinkToHand       = 0x04DEB060;
    constexpr uintptr_t MainGame_BanDrinkByID         = 0x04DEC000;
    constexpr uintptr_t MainGame_BlessDrinkByID       = 0x04DEC630;
    constexpr uintptr_t Progress_execAddSkill         = 0x04D1B3C0;
    constexpr uintptr_t Progress_execRemoveSkill      = 0x04D26D40;
    constexpr uintptr_t MainGame_CancelTrick          = 0x04DF96C0;
    constexpr uintptr_t MainGame_SetSkillSealed       = 0x04DF74B0;
    constexpr uintptr_t MainGame_SetSkillFaceDown     = 0x04DF72C0;
    constexpr uintptr_t Progress_SetCoinInternal      = 0x04E12820;
    constexpr uintptr_t MainGame_execPayRuleCost      = 0x04D26100;
    constexpr uintptr_t MainGame_execAddRuleGauge     = 0x04D1B7F0;
    constexpr uintptr_t MainGame_ResetRuleGauge       = 0x04DF5CD0;
    constexpr uintptr_t MainGame_ApplyFamSkillCombo   = 0x04DEB9F0;
    constexpr uintptr_t DrinkerStatus_SetTotalTP      = 0x04DAB0D0;
    constexpr uintptr_t DrinkerStatus_Bust            = 0x04DA9860;
    constexpr uintptr_t Progress_AddAlcoholMax        = 0x04E054D0;
    constexpr uintptr_t Soul_AcquireSoul              = 0x04E293E0;
    constexpr uintptr_t Soul_ResetRunState            = 0x04E344B0;
    constexpr uintptr_t Progress_AsyncSaveInternal    = 0x04E06510;
    constexpr uintptr_t Progress_DeleteSaveData       = 0x04E09660;
    constexpr uintptr_t Progress_SaveSkillToSave      = 0x04E12560;
    // UBCS_AchievementSubsystem::IsAchievementDisabled (dedicated 5-byte thunk; NEVER patch the
    // MSVC ICF-shared `xor al, al; ret` stub at 0x04480680 used by 573 UE5/UINavigation vtables).
    constexpr uintptr_t Achievement_IsDisabled        = 0x04D90F80;
} // namespace rva

namespace off {
    // UBCS_MainGameSubsystem
    constexpr uintptr_t MGS_Director                    = 0x00A8; // ABCS_MainGameDirector*
    constexpr uintptr_t MGS_Player                      = 0x00B0; // ABCS_Drinker_Player*
    constexpr uintptr_t MGS_Bartender                   = 0x00B8; // ABCS_Drinker_Bartender*
    constexpr uintptr_t MGS_CurrentPhase                = 0x00C0; // int32
    constexpr uintptr_t MGS_DrinkDeck                   = 0x00C8; // TArray<UObject*>
    constexpr uintptr_t MGS_GlassHandler                = 0x01E8; // ABCS_GlassPlacementHandler*
    constexpr uintptr_t MGS_PlayerDrinkHand             = 0x01F0; // TArray<UObject*>
    constexpr uintptr_t MGS_Board                       = 0x02A8; // ABCS_Board*
    constexpr uintptr_t MGS_CurrentFamSkill             = 0x02B0; // UObject*
    constexpr uintptr_t MGS_CurrentFamSkills            = 0x02B8; // TArray<UObject*>
    constexpr uintptr_t MGS_bIsRecoverCoinFlip          = 0x02C8; // bool
    constexpr uintptr_t MGS_bIsReverseGlassSelect       = 0x02C9; // bool
    constexpr uintptr_t MGS_MainGameRule                = 0x02D0; // UObject*
    constexpr uintptr_t MGS_bIsFinished1stCheer         = 0x0378; // bool
    constexpr uintptr_t MGS_CurrentTurn                 = 0x037C; // int32
    constexpr uintptr_t MGS_CoolOffAlcoholOverride      = 0x0390; // int32
    constexpr uintptr_t MGS_bWonCoinFlip                = 0x0394; // bool
    constexpr uintptr_t MGS_CoinGainedMultiplier        = 0x0398; // float
    constexpr uintptr_t MGS_CoinUsedMultiplier          = 0x039C; // float
    constexpr uintptr_t MGS_FamCoinGainedMultiplier     = 0x03A0; // float
    constexpr uintptr_t MGS_FamRuleGauge                = 0x0630; // int32
    constexpr uintptr_t MGS_LastSuggestedFamSkill       = 0x0680; // UObject*
    constexpr uintptr_t MGS_LastSuggestedFamSkillPartner = 0x0688; // UObject*
    constexpr uintptr_t MGS_PendingNextFamSkill         = 0x0698; // UObject*
    constexpr uintptr_t MGS_PendingNextFamSkillPartner  = 0x06A0; // UObject*

    // ABCS_Drinker
    constexpr uintptr_t Drinker_StatusComp              = 0x0340; // UBCS_DrinkerStatusComponent*
    constexpr uintptr_t Drinker_SkillComp               = 0x0348; // UBCS_DrinkerSkillComponent*

    // UBCS_DrinkerStatusComponent
    constexpr uintptr_t Status_bBusted                  = 0x0120; // bool
    constexpr uintptr_t Status_AlcoholCurrent           = 0x0124; // int32
    constexpr uintptr_t Status_AlcoholPrevious          = 0x0128; // int32
    constexpr uintptr_t Status_AlcoholMax               = 0x012C; // int32
    constexpr uintptr_t Status_AlcoholPercent           = 0x0130; // float
    constexpr uintptr_t Status_Level                    = 0x0188; // int32
    constexpr uintptr_t Status_LevelUpThreshold         = 0x018C; // int32
    constexpr uintptr_t Status_TotalTP                  = 0x0198; // int32
    constexpr uintptr_t Status_TotalAlcoholConsumed     = 0x019C; // int32
    constexpr uintptr_t Status_AlcoholState             = 0x01A0; // uint8
    constexpr uintptr_t Status_LastDrinkAlcoholPower    = 0x01A1; // uint8
    constexpr uintptr_t Status_OwnerDrinker             = 0x01C8; // TWeakObjectPtr or UObject*

    // ABCS_GlassPlacementHandler
    constexpr uintptr_t GPH_GlassesOnBoard              = 0x0310; // TArray<ABCS_Glass*>

    // ABCS_Glass
    constexpr uintptr_t Glass_DrinkData                 = 0x02E0; // UBCS_DrinkDataAsset*
    constexpr uintptr_t Glass_EffectToDrink             = 0x02E8; // FBCS_GlassEffectToDrink (float Multiplier)
    constexpr uintptr_t Glass_bIsOpenedToPlayer         = 0x02ED; // bool
    constexpr uintptr_t Glass_bIsKnownToPlayer          = 0x02EE; // bool
    constexpr uintptr_t Glass_bIsKnownToBartender       = 0x02EF; // bool
    constexpr uintptr_t Glass_SelectedBy                = 0x02F0; // ABCS_Drinker*
    constexpr uintptr_t Glass_PlacedBy                  = 0x02F8; // ABCS_Drinker*

    // UBCS_DrinkDataAsset
    constexpr uintptr_t DrinkData_DrinkID               = 0x0034; // int32
    constexpr uintptr_t DrinkData_Alcohol               = 0x004C; // int32

    // ABCS_SkillItem / UBCS_SkillItemDataAsset
    constexpr uintptr_t SkillItem_DataAsset             = 0x02B0; // UBCS_SkillItemDataAsset*
    constexpr uintptr_t SkillData_SkillItemID           = 0x0034; // int32

    // UBCS_MainGameStateAbility
    constexpr uintptr_t StateAbility_StateName          = 0x0480; // FString

    // UBCS_PlayerProgressSubsystem
    constexpr uintptr_t Progress_CurrentGameLevel       = 0x019C; // int32
    constexpr uintptr_t Progress_BaseHandLimit          = 0x0234; // int32
    constexpr uintptr_t Progress_CurrentCoins           = 0x0238; // int32
    constexpr uintptr_t Progress_CurrentAlcoholMax      = 0x023C; // int32
    constexpr uintptr_t Progress_PersistentAlcoholMaxBonus = 0x0240; // int32
    constexpr uintptr_t Progress_CurrentLP              = 0x0244; // int32
    constexpr uintptr_t Progress_CurrentMaxLP           = 0x0248; // int32
    constexpr uintptr_t Progress_CurrentPlayerLevel     = 0x024C; // int32
    constexpr uintptr_t Progress_CurrentTotalXP         = 0x0250; // int32
    constexpr uintptr_t Progress_CurrentRunAlcoholConsumed = 0x0258; // int32
    constexpr uintptr_t Progress_CurrentSoulCapacity    = 0x0264; // int32
    constexpr uintptr_t Progress_CurrentSoulVariety     = 0x0268; // int32
    constexpr uintptr_t Progress_CurrentRound           = 0x026C; // int32
    constexpr uintptr_t Progress_ClearedRound           = 0x0270; // int32
    constexpr uintptr_t Progress_CurrentLevelWinCount   = 0x0274; // int32
    constexpr uintptr_t Progress_CurrentSkillItems      = 0x0300; // TArray<UObject*>
    constexpr uintptr_t Progress_SkillItemRanks         = 0x0338; // TArray<int32>
    constexpr uintptr_t Progress_SaveData               = 0x03D8; // UObject*
    constexpr uintptr_t Progress_DrinkCache             = 0x0420; // TArray<UObject*>
    constexpr uintptr_t Progress_SkillItemCache         = 0x0470; // TArray<UObject*>

    // UBCS_SoulSubsystem
    constexpr uintptr_t Soul_AcquiredSoulCounts         = 0x0078; // TMap / TArray
    constexpr uintptr_t Soul_CachedPassiveTotals        = 0x0248; // FBCS_SoulModifierTotals
    constexpr uintptr_t Soul_ActiveRoundTotals          = 0x02B0; // FBCS_SoulModifierTotals
    constexpr uintptr_t Soul_SoulCache                  = 0x0320; // container
} // namespace off

} // namespace ue
