# Native Stage Presentation Contract (T1)

Status: frozen contract for Waves 1+. T1 defines the presentation boundary, fence,
and test fake only. It does **not** wire a production native stage adapter or change
match authority. Canonical duel state lives in DuelCore; the native game is a
presentation surface during PvP.

## 1. Verified UE 5.8 RVAs and offsets

Image base is `0x140000000`; addresses below are module-relative (RVA). PE guard:
timestamp `0x8ED99CFF`, image size `0x093DE000` (see `src/game_offsets.hpp`).

| Symbol | RVA / offset | Notes |
|---|---:|---|
| `GEngine` | `0x089A1348` | Engine global |
| `GUObjectArray` objects / count | `0x0891BB00` / `0x0891BB08` | Chunked object array (`FUObjectItem**`, `int32`) |
| `UBCS_MainGameSubsystem::Start` exec | `0x04D2A4B0` | UFunction thunk |
| `UBCS_MainGameSubsystem::Start` impl | `0x04DF81F0` | Native implementation |
| `UBCS_MainGameSubsystem::End` | `0x04DEFC00` | Match teardown |
| `MainGameState_Transition` | `0x04E03940` | State-ability transition implementation |
| `UBCS_GamePhaseSubsystem::StartGamePhase` | `0x04DD6B90` | Ends competing phases, broadcasts start |
| `UBCS_SearchModeSubsystem::Start` exec | `0x04D2A550` | UFunction thunk |
| `UBCS_SearchModeSubsystem::Start` impl | `0x04E200F0` | Native implementation |
| `UGameplayStatics::OpenLevel` native | `0x02892CF0` | Map/travel entry |
| `UEngine::SetClientTravel` | `0x030581B0` | Async travel path called by OpenLevel |
| `UWorld::BeginDeferredSpawn` | `0x02876750` | Deferred actor spawn |
| `UWorld::SpawnActor` | `0x02A07040` | Actor spawn |
| `AActor::FinishSpawning` | `0x023FB620` | Finish deferred spawn |
| `APlayerController` getter | `0x028848A0` | Local player controller |
| `APawn` getter | `0x02C7C620` | Local pawn |
| `APlayerController::GetPlayerViewPoint` | `0x02C7C920` | Camera origin/forward for aim |
| `StaticFindObject` | `0x015001A0` | Object lookup |
| `StaticLoadClass` | `0x01500B40` | Class lookup |
| `ABCS_InteractObject::Interacted` exec | `0x04D23590` | Native E-chain entry |
| `ABCS_InteractObject::Interacted` impl | `0x04DC9450` | Native implementation |
| `ABCS_Drinker_Bartender` static class | `0x04CEB4A0` | Reference class; do not spawn for proxy |
| `ABCS_Drinker_Bartender::PaperZDAnimation` | `+0x398` | PaperZD component offset; reference only |
| `ABCS_SearchModeCharacter` static class | `0x04D05700` | Local first-person class; do not replicate |
| `UBCS_SearchModeSubsystem::SearchModePlayer` | `+0x60` | Local player registration; must not be overwritten |
| `UBCS_MainGameSubsystem::Player` | `+0xB0` | Native player pointer; read-only in PvP |
| `UBCS_MainGameSubsystem::Bartender` | `+0xB8` | Native Bartender pointer; must not be overwritten |

Additional verified arena offsets used by presentation read-only projection
(declared in `src/game_offsets.hpp`): `MGS_CurrentPhase +0xC0`,
`MGS_CurrentTurn +0x37C`, `MGS_CurrentFamSkill +0x2B0`, `MGS_FamRuleGauge +0x630`,
`Glass_DrinkData +0x2E0`, `Glass_bIsOpenedToPlayer +0x2ED`,
`Glass_bIsKnownToPlayer +0x2EE`, `Glass_bIsKnownToBartender +0x2EF`,
`Glass_SelectedBy +0x2F0`, `Status_bBusted +0x120`,
`Status_AlcoholCurrent +0x124`, `Status_AlcoholMax +0x12C`,
`Status_TotalTP +0x198`, `Status_AlcoholState +0x1A0`.

## 2. Frozen contract (`src/pvp/stage_api.hpp`)

Pure C++17, namespace `pgmp::pvp`, no `Windows.h` / UE / socket / save headers.

### Lifecycle (`IStageAdapter`)

```
Uninitialized --prepare--> Prepared --bind--> Bound --present--> Active
                                                        ^          |
                                                        | paused   v
                                                       Active <--present(paused=false)-- Paused
Any state --teardown--> Uninitialized
prepare from Failed -> Prepared (only Uninitialized/Failed may prepare)
```

- `prepare(StageMode, StageSeatView)` enables PvP fencing and resets records.
- `bind()` is legal only from `Prepared`; it attaches cue/input sinks.
- `present(const StageFrame&)` is legal only from `Bound`/`Active`/`Paused`.
  Presenting before bind is rejected without changing state. A frame with
  `mode`/`viewer_seat` different from `prepare` is rejected. `frame.paused`
  selects `Paused` vs `Active`.
- `enqueue_cue(const StageCue&)` is legal only in `Active`. Duplicate `cue_id`
  is ignored. A cue with `supported_hint == false` is degraded to
  `StageCueKind::NeutralTransition`; all other fields, including cue revision,
  are preserved and no presented-frame revision/state is modified.
- `poll_input(StageInputEvent&)` releases only fenced inputs that are still legal
  at poll time. Inputs are rejected when lifecycle is not `Active`, when the
  current frame is paused, when `expected_revision != frame.revision`, or when
  `input_id` was already accepted.
- `teardown()` clears all bindings/sinks, pending inputs, frames, cues, dedupe
  sets, violations, and returns to `Uninitialized`, allowing a clean re-prepare.
- `last_error()` carries the latest rejection reason (cleared on success and
  teardown).

### `StagePresentationFence`

- Tracks `fencing_active` (enabled by `prepare`, disabled/reset by `teardown`).
- Deduplicates `cue_id` and accepted `input_id` values.
- Rejects paused / non-Active / revision-mismatched inputs.
- Degrades unsupported cues to `NeutralTransition` without mutating revisions.
- `guard_native_mutation(NativeMutationAttempt)` returns `false` and records the
  attempt in `violations()` while fencing is active; returns `true` when inactive.
- `reset()` clears cue/input dedupe sets and violation log; callers control the
  active flag explicitly.

## 3. 22 `GA_MainGameState_*` presentation / fallback matrix

Every native state is presentation-only. Native state code may not drive
canonical state, advance the match, roll RNG, or write progression/saves.
`StagePhase`/`StageCueKind` are the only contract exposed to the stage.

| # | Native state asset | Target `StagePhase` | Primary cue | Presentation path | Fallback when unavailable |
|---:|---|---|---|---|---|
| 1 | `GA_MainGameState_Start` | `RoundPrepare` | `PhaseBanner` | Native phase banner + round setup widgets | `NeutralTransition` |
| 2 | `GA_MainGameState_CoinFlip` | `CoinFlip` | `CoinFlipAnim` | Native coin-flip presentation | `NeutralTransition` |
| 3 | `GA_MainGameState_ShuffleDrinksOnBoard` | `RoundPrepare` | `GlassShuffle` | Native glass shuffle; board view-model remains authoritative | `NeutralTransition` + static glasses |
| 4 | `GA_MainGameState_PlayDrinkToBoard` | `RoundPrepare` | `DishShowcase` | Native pour/board placement visuals | `NeutralTransition` + glass HUD |
| 5 | `GA_MainGameState_SelectGlassPlayer` | `GlassCommitFirst` or `GlassCommitSecond` (by `first_seat`) | `GlassSelectHidden` | Native local/remote selection highlight + turn prompt | `NeutralTransition` + prompt overlay |
| 6 | `GA_MainGameState_SelectGlassBartender` | Remaining `GlassCommit*` | `GlassSelectHidden` | Native remote/Fam pick indicator; AI decision is fenced | `NeutralTransition` + remote pick overlay |
| 7 | `GA_MainGameState_SelectedGlassBoth` | `GlassReveal` | `GlassRevealAnim` | Native glass open/reveal animation | Static opened glasses from frame |
| 8 | `GA_MainGameState_ReduceAlcohol` | `DrinkResolve` | `DrinkAnim` | Native drink/alcohol resolution animation | `NeutralTransition` + HUD deltas |
| 9 | `GA_MainGameState_1stCheers` | `RoundEnd` | `PhaseBanner` | First-round cheer banner | `NeutralTransition` |
| 10 | `GA_MainGameState_Cheer` | `RoundEnd` | `DrinkAnim` | Cheer/drink resolution animation | `NeutralTransition` + HUD result |
| 11 | `GA_MainGameState_DrawCard` | `CardPhaseHost` or `CardPhaseClient` | `PhaseBanner` | Native hand/draw presentation driven by local hand view-model | `NeutralTransition` + hand list update |
| 12 | `GA_MainGameState_ChoiseSkillItem` | `CardPhaseHost` or `CardPhaseClient` | `PhaseBanner` | Native skill-item choice widget | `NeutralTransition` + decision prompt |
| 13 | `GA_MainGameState_SelectTrickCard` | `CardPhaseHost` or `CardPhaseClient` | `CardPlayedAnim` | Native card select/play presentation | `NeutralTransition` + card list update |
| 14 | `GA_MainGameState_SuggestChangeRules` | `FamRuleProposal` | `FamRuleCutIn` | Native Fam-rule proposal cut-in | `NeutralTransition` + rule prompt overlay |
| 15 | `GA_MainGameState_CustomDeck` | `RoundPrepare` | `NeutralTransition` | Native deck setup visuals only | `NeutralTransition` |
| 16 | `GA_MainGameState_BustPlayer` | `MatchEnd` | `BustAnim` | Native player bust animation | `NeutralTransition` + `MatchResultBanner` |
| 17 | `GA_MainGameState_BustBartender` | `MatchEnd` | `BustAnim` | Native remote/Fam bust animation | `NeutralTransition` + `MatchResultBanner` |
| 18 | `GA_MainGameState_BustBoth` | `MatchEnd` | `BustAnim` | Native both-bust animation; draw result | `NeutralTransition` + `MatchResultBanner` |
| 19 | `GA_MainGameState_GameOver` | `MatchEnd` | `MatchResultBanner` | Result banner only; no LP/story save | `MatchResultBanner` overlay |
| 20 | `GA_MainGameState_Ending` | `MatchEnd` | `MatchResultBanner` | Suppressed in PvP; return to lobby | `NeutralTransition` + lobby return |
| 21 | `GA_MainGameState_Ending_01` | `MatchEnd` | `MatchResultBanner` | Suppressed in PvP; return to lobby | `NeutralTransition` + lobby return |
| 22 | `GA_MainGameState_Ending_02` | `MatchEnd` | `MatchResultBanner` | Suppressed in PvP; return to lobby | `NeutralTransition` + lobby return |

`LobbyIdle` is the host/client SearchMode lobby presentation state; `Paused` is
the transport-loss/reconnect pause frame. `DishDecision` maps to the reroll
prompt during round setup. Exact transition order remains owned by DuelCore,
not by these presentation labels.

## 4. Permission and fencing matrix

| Native activity | Allowed during PvP stage? | Enforcement |
|---|---|---|
| Render scene, board, glasses, cards, drinks, rules, widgets, audio | Yes, render-only | Driven by `StageFrame`/`StageCue`; no canonical writes |
| Read object fields for perspective projection | Yes, read-only | Snapshot/copy values; never retain stale pointers across travel |
| Local first-person camera/pawn, view point, aim ray | Yes, read-only | `GetPlayerController`/`GetPawn`/`GetPlayerViewPoint` |
| Map load / SearchMode lobby presentation | Yes, coordinated | `OpenLevel`/`SetClientTravel`; guest interactions and objectives fenced |
| Phase banner/transition presentation | Yes, presentation-only | `present`/`enqueue_cue` only; never calls transition logic |
| Progression writes (coins, XP, alcohol max, skill ranks, unlocks) | **No** | Fence blocks + logs `ProgressionWrite`; no original save |
| Save writes (`AsyncSaveInternal`, `DeleteSaveData`, `SaveSkillToSave`) | **No** | Fence blocks + logs `SaveWrite`; save isolation redirects MP storage only |
| Native RNG (coin flip, dish draw, shuffle, card draw, AI rolls) | **No** | Host DuelCore RNG only; fence logs `NativeRngCall` |
| Native match advance (`MainGameState_Transition` logic, score/round state) | **No** | Fence logs `NativeMatchAdvance`; state transition may be observed for presentation only |
| AI glass pick (`SelectGlass_Algorithm`) | **No** | Mode A host policy; Mode B client decision; fence logs if invoked |
| BeginPlay subsystem registration / `RegisterBartender` / `SearchModePlayer` overwrite | **No** | Custom proxy actor only; offsets `0x60`/`0xB0`/`0xB8` must stay unchanged |
| Native input dispatch / auto-play actions | **No** | All input via `StageInputEvent` + fence; native input swallowed while PvP active |
| Soul/economy/achievement/story progression and endings | **No** | Blocked and logged; duel result returns to lobby, no LP/candles |
| Guest SearchMode interactions, doors, souls, rabbits, keys | **No** | Client guest lobby fences all interactions except invite acceptance |

Any blocked attempt is recorded as a `NativeMutationAttempt` for probe logs and
tests; fencing failure is a release blocker, not a fallback path.

## 5. PaperFlipbook 2D Fam avatar rendering plan

The game has **no 3D skeletal character assets**. Visible Fam/Bartender is a 2D
PaperZD/PaperFlipbook stack; the local `ABCS_SearchModeCharacter` is a
first-person invisible body. Remote avatars therefore use 2D Fam flipbooks.

- **Assets:** enumerate `PF_FAM_*_FRONT` / `PF_FAM_*_BACK` flipbooks and
  `DA_FamAnim_*` animation descriptors during the real-game probe; build an
  explicit `anim_state -> flipbook` table (idle/walk/select/cheer/bust).
- **Proxy actor:** spawn a mod-owned `AMP_RemoteAvatar` via
  `UWorld::BeginDeferredSpawn` (`0x02876750`) or `UWorld::SpawnActor`
  (`0x02A07040`), configure root/flipbook/nameplate/tint, then
  `FinishSpawning` (`0x023FB620`). Do **not** derive from
  `ABCS_Drinker_Bartender` (`0x04CEB4A0`) or `ABCS_SearchModeCharacter`
  (`0x04D05700`), and never call their BeginPlay registration paths.
- **Rendering path:** minimal path is a bare `UPaperFlipbookComponent` on the
  proxy, loading the `PF_FAM_*` pair directly. Use a PaperZD animation component
  only if the probe proves a flipbook requires its state machine;
  `ABCS_Drinker_Bartender::PaperZDAnimation +0x398` is a reference, not a call
  target. Missing animation assets fall back to a static idle flipbook.
- **Registration invariant:** spawning the proxy must not write
  `UBCS_SearchModeSubsystem::SearchModePlayer +0x60`,
  `UBCS_MainGameSubsystem::Player +0xB0`, or
  `UBCS_MainGameSubsystem::Bartender +0xB8`. The probe asserts these pointers
  before/after spawn and after every lobby/duel transition.
- **Presentation:** billboard/fixed yaw toward viewer, distinct tint per seat,
  Slate nameplate (no reliance on font/TextRender quirks), non-colliding, no
  native interactable claim. Transform sync ~20 Hz with interpolation from the
  peer pawn/camera; host and client each render only the remote seat.
- **Aim/invite math:** use `GetPlayerController` (`0x028848A0`), `GetPawn`
  (`0x02C7C620`), and `GetPlayerViewPoint` (`0x02C7C920`); ray test against the
  remote avatar bounds with configurable max distance (default 300 cm).
  `InviteSend/Accept/Reject` enter through `StageInputEvent`; native E dispatch
  is swallowed while an invite candidate/prompt owns the action.
- **Lobby auto-entry:** host must be idle in SearchMode lobby before accepting
  a client. Client loads the advertised map through `OpenLevel` (`0x02892CF0`)
  / `SetClientTravel` (`0x030581B0`), starts a guest SearchMode presentation
  via `SearchModeSubsystem::Start` (`0x04D2A550`/`0x04E200F0`), and all guest
  native interactions/progression are fenced. Host-only interactables, souls,
  rabbits, keys, and doors are not synchronized.

## 6. Mandatory real-game probe checklist (Windows / Proton)

Run on a game-capable Windows/Proton host with two instances of the exact same
build. Verify PE timestamp/size and every RVA/offset before proceeding. Linux
loopback tests cannot prove DX rendering, input capture, or flipbook display.

- [ ] **Build identity:** PE timestamp `0x8ED99CFF`, image size `0x093DE000`; all
  hook prologues verify; `GEngine` and `GUObjectArray` resolve.
- [ ] **Phase entry/exit:** host idle in SearchMode lobby; `MainGameSubsystem::Start`
  (`0x04D2A4B0`/`0x04DF81F0`) reaches impl; `StartGamePhase` (`0x04DD6B90`) ends
  SearchMode and broadcasts; `MainGame_End` (`0x04DEFC00`) clears match state.
- [ ] **Stage lifecycle:** `prepare -> bind -> present -> teardown` logs in order;
  present before bind rejected; teardown releases every binding/callback and
  returns to `Uninitialized`; clean re-prepare succeeds.
- [ ] **All 22 states:** each `GA_MainGameState_*` either presents its mapped cue
  or degrades to `NeutralTransition`; no cue changes canonical/frame revision;
  duplicate `cue_id` is ignored.
- [ ] **Input fence:** `poll_input` returns only valid Active, unpaused, revision-
  matching events; duplicate `input_id` rejected; paused or stale input rejected;
  native E/card/glass inputs do not fire while PvP owns input.
- [ ] **Native mutation guard:** during PvP, simulated/real attempts at
  progression write, save write, native RNG, native match advance, AI glass pick,
  and subsystem registration are blocked and logged as violations. Original save
  files are unchanged (hash/mtime check); any authorized write stays under
  `SaveGames_MP`.
- [ ] **Lobby/travel:** host rejects connection outside idle lobby/transition;
  client enters host map automatically; guest interactions are inert; host-local
  interactables are not synced; invite disabled during duel/result.
- [ ] **Avatar/aim/E:** custom proxy renders `PF_FAM_*_FRONT/_BACK` with distinct
  tint/nameplate; no overwrite of `SearchModePlayer +0x60`, `Player +0xB0`, or
  `Bartender +0xB8`; no collision/interactable side effects; aim ray hits and E
  shows prompt; accept/reject/timeout paths do not double-fire native E.
- [ ] **Duel integration (requires T4/T8/T10):** Mode A full round, Mode B client
  Fam glass decision with host accept/reroll, rule proposal, bust/draw, pause and
  reconnect resume, host drop return-to-lobby, and re-invite.
- [ ] **Sign-off:** minimum board, local hand, phase transition, and input-capture
  behaviors are proven on the real game. Any state-fence or input-fence failure
  blocks T7/T10 and release; missing animation assets may only degrade to
  `NeutralTransition`.
