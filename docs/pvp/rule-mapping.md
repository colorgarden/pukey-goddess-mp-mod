# PvP Rule Mapping (T5) — Mode A Symmetric vs Mode B Client-Fam

Status: reviewed T5 implementation contract. The canonical rule catalog stays in
`content/pvp/rules.csv` (16 active rules, ids `1..16`). This document and
`content/pvp/rules_mode_a.csv` record the exact execution mapping implemented by
`pgmp::pvp::DefaultEffectExecutor` (`src/pvp/duel_rules.cpp`) together with
`card_exec` (`src/pvp/duel_cards.cpp`) and `effect_ops` (`src/pvp/effect_ops.cpp`).

## 1. How rules are applied globally (no double stacking)

`DefaultEffectExecutor::evaluate_active_rules(const DuelState&)` derives the
complete `RuleEvaluationSummary` fresh from `state.active_rules` every call. It
does **not** read or multiply the cached `DuelState` fields, so repeated
evaluation or repeated `on_round_rules_activated` calls never double-stack
multipliers.

`DefaultEffectExecutor::on_round_rules_activated(DuelState&, out_events)` then
**assigns** (not multiplies) the six global state fields from the summary:

- `state.coin_gain_mult`
- `state.coin_used_mult`
- `state.glass_alcohol_mult`
- `state.fam_gauge_mult`
- `state.trick_tax_cost`
- `state.brain_fog_req_bonus`

After the assignment it recomputes every non-destroyed board glass
`final_alcohol` from `base_alcohol * multiplier * glass_alcohol_mult`, clamped
to `[-99, 99]`. Drinks with `ignore_glass_mult` (Water id `30`, alcohol `-3`)
always keep `final_alcohol = base_alcohol` regardless of multipliers.

Rule presence is evaluated as booleans, so duplicate/unknown ids cannot apply a
rule twice and unknown rule ids are ignored fail-closed.

## 2. Reviewed 16-rule mapping

| ID | Slug | Scope | Mode A (symmetric) | Mode B (Host vs Client Fam) | Deterministic formula / timing |
|---:|---|---|---|---|---|
| 1 | `double` | Shared | `coin_gain x2`, `coin_used x2`, `glass_alcohol x2`, `fam_gauge x2` | Same shared `x2` for both seats | `evaluate_active_rules` returns 2 for all four multipliers; assigned once globally |
| 2 | `triple` | Shared | `coin_gain x3`, `coin_used x3`, `glass_alcohol x3`, `force_next_turn_rule_trigger = true` | Same shared `x3`; single global next-turn trigger | `fam_gauge_mult` is not changed by `triple`; boolean flag prevents stacking |
| 3 | `water_chaser` | Shared | `bottle_mix_water = true`; mixes Water (30, `-3`) into the shared bottle pool | Same shared mix | Idempotent board + `dish_drink_ids` mix; Water ignores glass multipliers |
| 4 | `hellspirytus` | Shared | `bottle_mix_hellspiritus = true`; mixes Hellspiritus (40, `+9`) into the shared bottle pool | Same shared mix | Idempotent board + `dish_drink_ids` mix; final clamped `[-99, 99]` |
| 5 | `astaquila` | Competitive | Halves **both** seats' `alcohol_current` (`floor(v / 2)`); mixes Astaquila (120) with degree `max(host_halved, client_halved)`; `bottle_mix_astarquila = true` | Halves **only Client (Fam)** `alcohol_current`; Astaquila degree = halved Client value; Host unchanged | Mode A degree = `max(floor(host/2), floor(client/2))`; Mode B degree = `floor(client/2)` |
| 6 | `chaos_trick` | PerDrinker | Replaces each seat's non-status hand cards with random unlocked active cards using `RngStreamId::CardDraw`; excludes `101` DemonLiver and `201` Baddrunk | Same per-seat replacement for both seats | Status cards preserved; excluded hard-coded `{101, 201}` |
| 7 | `sudden_death` | Shared | `bottle_pool_strong_only = true` (pool restricted to degree `>= 5`) | Same shared restriction | `kStrongDrinkDelta = 5` |
| 8 | `brain_fog` | Shared | `+20` required alcohol for all cards globally; `brain_fog_req_bonus = 20` | Same `+20` for both seats | Effective bonus = `max(state.brain_fog_req_bonus, 20 if rule 8 active)` applied once; PukeyKiss offset is applied before bonus |
| 9 | `armageddon` | Shared | `bottle_pool_armageddon = true`; pool restricted strictly to Water (30) and Hellspiritus (40) | Same shared restriction | Allowed ids `{30, 40}` |
| 10 | `limit` | PerDrinker | Picks 1 random usable active card type per seat into `locked_card_id_this_turn` via `RngStreamId::RandomTarget`; other types denied `TrickTypeLocked` | Same per-seat lock for Host and Client | Candidates = distinct non-status card ids in hand, else unlocked non-status ids; uniform via `RandomTarget` |
| 11 | `demons_decree` | PerDrinker | Drinking alcohol inverted for **both** seats (`invert_alcohol = true`, reduces instead of increases) | Only Client (Fam) inverted; Host normal | `compute_drink_adjustments` sets `invert_alcohol` per mode/seat |
| 12 | `last_call` | Shared | Both seats defeated only by overkill `>= max + 10`; non-overkill bust resets to `max - 6`; `overkill_only_active = true` | Applies only to Client (Fam); Host normal | `overkill_only_finish = true`, `overkill_reset_below_max = 6` per mode/seat |
| 13 | `hangover` | PerDrinker | Replaces 1 random non-status hand card per seat with Baddrunk (201) at matching rank, `remaining_turns = 2` | Same per-seat replacement for both seats | `RngStreamId::RandomTarget`; keeps card instance id, replaces card id, preserves rank |
| 14 | `femmes_blessing` | Competitive | In `on_post_drink_rules`, any seat whose drank degree is strictly lower than the other's gets `alcohol_max = max(1, alcohol_max - 10)`; tie = neither penalized | Compares Host against Client (Fam); penalizes Host if Host degree `<=` Fam degree; Fam never penalized | Penalty `max(1, alcohol_max - 10)` |
| 15 | `trick_tax` | Shared | Adds coin cost `trick_tax_cost = 20 * coin_used_mult` per card played; denies `CoinShortage` if coins insufficient; deducts on accepted play | Same shared tax | Effective tax = `max(state.trick_tax_cost, 20 * effective coin_used_mult)`; `coin_used_mult` is taken fresh from double/triple without double-stacking with the cached field |
| 16 | `prohibition` | PerDrinker | Seals 1 random hand card per seat (`sealed = true`) for this turn; sealed card denied `Sealed` | Same per-seat sealing for both seats | Prefer non-status hand cards, else any hand card; chosen via `RngStreamId::RandomTarget` |

`content/pvp/rules_mode_a.csv` carries the same 16 rows in machine-readable form
(columns: `id, slug, name_zh, scope, mode_a_mapping, global_application,
mode_b_mapping, formula_or_timing, code_anchor`).

## 3. Mode B: Client Paid Fam-Rule Cast

`DefaultEffectExecutor::can_cast_paid_fam_rule` / `cast_paid_fam_rule` implement
the paid Client (Fam) rule cast:

1. The rule id must exist in `catalog::rules()` (unknown ids fail closed).
2. `state.seats[caster].cap.can_cast_paid_fam_rule` must be true.
3. Cost is `rule->cost * state.coin_used_mult` (`out_cost` reports it even on a
   capability/coin failure once the rule exists).
4. `state.seats[caster].coins >= cost`.

On success the cost is deducted **immediately** from the caster's own coin pool
(never refunded if the Host later rerolls or changes the proposal),
`rule_id` is appended to `state.queued_rule_proposals`, and one `DuelEvent` with
kind `event_kind::PaidFamRuleCast` (2003) is emitted with `arg0 = rule_id`,
`arg1 = cost`, `arg2 = remaining coins`.

`pick_rule_candidate` selects uniformly from catalog rules excluding
`exclude_rule_id` and all rules already in `state.active_rules`, using
`RngStreamId::RuleCandidate`; it returns `0` when no rule is eligible.

## 4. Card deny order and validation

`card_exec::can_play_card` validates in this order:

1. `cap.has_player_kit && cap.can_play_cards` -> `FamRestriction`
2. `instance_id` present in actor hand / known card def -> `InvalidItem`
3. Status card (`is_status` / `CardPool::Status`) -> `NotSelectable`
4. `CardInstance::sealed` -> `Sealed`
5. `locked_card_id_this_turn != 0 && card_id != locked` -> `TrickTypeLocked`
6. Glass target validation (Check: unopened by actor; Blessing/Breakthrough/HeavenOrHell: usable non-destroyed glass) -> `NoTargetGlass`
7. `alcohol_current < effective_card_required_alcohol` -> `RequiredAlcohol`
8. `coins < effective_trick_tax` -> `CoinShortage`

`execute_card` re-validates via `can_play_card`, removes the card from hand,
records it in `played_cards_this_round`, deducts the trick tax, applies the card
effect, and emits one `CardPlayed` event.

## 5. Card execution summary (12 catalog cards)

| Card ID | Slug | Rank 1..4 behavior |
|---:|---|---|
| 1 | `check` | Requires an unopened target glass; marks `opened_by_mask |= 1 << actor`. Rank 2/3/4 rolls 30%/60%/90% via `DecisionRoll` to open a second random unopened glass via `RandomTarget`. |
| 2 | `double_fist` | `ends_card_phase = true`, `actor_glass_picks = 2`. Rank 2/3/4 rolls 10%/25%/50% via `DecisionRoll` to set `halve_two_glass_gain` (marked by a second card-2 entry in `played_cards_this_round`). |
| 3 | `cool_off` | `alcohol_current -= 8` (rank 1..3) or `-= 10` (rank 4), clamped `>= 0`; `alcohol_max -= 3/2/1/1`, clamped `>= 1`; reclassifies `alcohol_state`. |
| 4 | `demons_blessing` | Target non-destroyed glass `multiplier *= 2/3/4/5` (ranks 1..4), `blessed_count += 1`, `final_alcohol` recomputed clamped `[-99, 99]`; Water ignores multipliers. |
| 5 | `bell_of_confusion` | `ends_card_phase = true`. Fails with 50%/30%/10%/0% roll via `DecisionRoll`; on success `opponent_glass_picks = 2`. |
| 6 | `breakthrough` | `ends_card_phase = true`, destroys target glass, `skips_actor_glass_pick = true`. Rank 2: 50% roll for 1 Check; rank 3: 1 Check; rank 4: 2 Checks added to hand (capped by positive `base_hand_limit`). |
| 7 | `doping` | Adds `max(1, glasses_drunk_this_match)` DemonLiver (101) status cards with the played card's rank and `remaining_turns = 2`. |
| 8 | `heaven_or_hell` | Transforms target glass to Water (30, `-3`) when `coin_choice == 0`, else Hellspiritus (40, `+9`); updates `base_alcohol`/`final_alcohol`. |
| 9 | `pukey_kiss` | Requirement `max(0, alcohol_max - offset)` with offsets 4/3/2/1; `ends_card_phase = true`; `transfer_turn_alcohol_to_opponent = true`; trims hand to at most 0/1/2/3 Check cards for ranks 1..4, discarding the rest. |
| 10 | `resetting_shot` | Replaces all non-status hand cards with random unlocked active cards via `CardDraw` (excludes status/101/201); rank 2/3/4 grants a bonus Check with 25%/50%/100% (rank 2/3 roll via `DecisionRoll`, rank 4 automatic). |
| 101 | `demon_liver` | Status, not playable (`NotSelectable`); passively subtracts `rank` per cup via `compute_drink_adjustments`. |
| 201 | `baddrunk` | Status, not playable (`NotSelectable`); passively adds `rank` per cup via `compute_drink_adjustments`. |

## 6. Deterministic assumptions documented for review

- Integer halving (rule 5, Astaquila) uses floor division on non-negative
  `alcohol_current`.
- Rule 5 Mode A degree uses `max` of the two halved values; Mode B uses the
  halved Client value.
- Bottle mixing places the drink into the first board slot already holding that
  drink, else the first empty/destroyed slot, else slot 2; `dish_drink_ids` at
  the same index is updated to match.
- Hand additions from cards 6 and 10 are capped when `base_hand_limit > 0`;
  `base_hand_limit == 0` means no cap in the pure effect layer. Overflow cards
  are not added (no invented coin conversion).
- Card 2's successful `halve_two_glass_gain` roll is persisted through the
  existing serialized state by recording card id 2 a second time in
  `played_cards_this_round` (`validate_invariants` permits duplicate ids there).
- Event kind tags live in `pgmp::pvp::effect_ops::event_kind`; event ids are
  monotonic via `DuelState::last_event_id` and carry the current `revision`.
- Unknown card ids deny `InvalidItem`, unknown rule ids are ignored by
  evaluation/activation, and cast of an unknown rule id returns `false`.
