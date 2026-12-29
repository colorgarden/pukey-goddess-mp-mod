# Mode B Behavior — Host Player vs Client Fam/Bartender (T9)

Status: implementation contract for `pgmp::pvp::ModeBPolicy`
(`src/pvp/duel_mode_b.hpp/.cpp`). This layer sits on top of `DuelState`,
`DuelEngine`, and `IEffectExecutor` and enforces the Mode B seat ownership,
decision routing, paid Fam-rule wallet, and UI option projection. DuelCore
remains the sole authority for state transitions; the native Bartender AI is
never used.

## 1. Seat ownership

| Capability | Host (original Player) | Client (original Fam/Bartender) |
|---|---|---|
| Player kit / hand / hand limit | Yes | No |
| `PlayCard` / `PassCardPhase` | Yes | **No** |
| `AcceptDish` / `RerollDish` | Yes | **No** |
| `AcceptRuleProposal` / `RerollRuleProposal` | Yes | **No** |
| `CommitGlassPick` on own glass turn | Yes | Yes (Fam's glass) |
| `CastPaidFamRule` | **No** | Yes, from Client's own wallet |
| Wallet | `seats[0].coins` (player wallet) | `seats[1].coins` (Fam paid-rule wallet) |
| Round coin reward (`has_player_kit`) | Yes | No |

`make_seat_capability` encodes the same split: in Mode B Client has no player
kit, cannot play cards, cannot reroll dish, cannot decide rules, but can cast
paid Fam rules and pick glasses. `ModeBPolicy::validate_intent` rejects every
forbidden Client action with an explicit reason and rejects Host
`CastPaidFamRule` in Mode B.

## 2. Coin pools and paid Fam-rule flow

- Host's player wallet (`seats[0].coins`) pays Host actions: dish rerolls,
  rule proposal rerolls, card trick tax, and any player-kit costs.
- Client's Fam wallet (`seats[1].coins`) is seeded by the fair profile
  (`fam_starting_coins`) and is spent **only** on paid Fam-rule casts.
- `CastPaidFamRule` is allowed during `DishDecision`, `CardPhaseFirst/Second`,
  and `GlassCommitFirst/Second`, and only with Client's own coins.
- Cost is `rule->cost * state.coin_used_mult` (catalog rule ids `1..16`; unknown
  ids fail closed). `ModeBPolicy::list_castable_fam_rules` returns all 16
  catalog rules sorted by `rule_id` with `{rule_id, cost, affordable}` for the
  Client HUD.
- On cast, coins are deducted **immediately** from `seats[1].coins`, the rule id
  is appended to `state.queued_rule_proposals`, and `PaidFamRuleCast` (2003) is
  emitted with `arg0=rule_id`, `arg1=cost`, `arg2=remaining coins`.
- The queued proposal is owned by Host when it reaches the proposal phase
  (`rule_proposal_owner` returns Host in Mode B). Host may accept it or pay
  Host's own coins to reroll/change it. Client's deducted coins are
  **non-refundable** in either case; no refund path exists.

## 3. Host-only dish decision and rerolls

`dish_decision_owner` always returns Host in Mode B, even when the coin flip
made Client `first_seat`. `AcceptDish` and `RerollDish` are Host-only. Host's
first reroll per turn is free; subsequent rerolls cost
`20 * coin_used_mult` from Host's wallet. Client `AcceptDish`/`RerollDish`
intents are rejected by `ModeBPolicy::validate_intent`.

## 4. Glass picking and disabled native AI

- Glass pick order follows `state.first_seat`: the first seat commits, then the
  other seat picks from the remaining glasses (`GlassCommitFirst/Second`).
- Client may `CommitGlassPick` only when `pending_decision.seat == Client` and
  the phase is a glass-commit phase; Client selects Fam's glass from remaining
  valid board slots.
- Host may never `CommitGlassPick` when `pending_decision.seat == Client`.
  `validate_intent` rejects it explicitly and `native_ai_allowed(state)` always
  returns `false` in both Mode B and Mode A, so native Bartender glass AI is
  strictly disabled and cannot substitute a pick.

## 5. Decision routing and next-round rule activation

`ModeBPolicy::submit_checked` runs `validate_intent` first and then delegates
to `DuelEngine::submit_intent`; rejected intents leave state, revision, hash,
and RNG cursors unchanged.

`build_mode_b_decision_options(state, seat)` returns typed options only for the
seat's currently pending decision:

- Host: `DishAccept`/`DishReroll`, `CardPlay` (per playable hand card) plus
  `CardPass`, `GlassPick` on Host's own glass turn, and
  `RuleAccept`/`RuleReroll`.
- Client: only `GlassPick` on Client's own glass turn. Client is never shown
  card, dish, or rule-proposal economy options.
- Host is never shown Fam (Client) glass-pick options.
- Client's paid Fam-rule choices come from `list_castable_fam_rules`, not the
  pending-decision option list.

Accepted rule proposals (including accepted paid Fam-rule proposals) go into
`state.pending_next_round_rules` and are promoted into `state.active_rules`
only at the next `begin_round`; they never activate in the current round.

## 6. Asymmetric Fam rule effects (Mode B)

Shared rules apply equally to Host and Client. The original asymmetric rules
are:

- **Rule 5 Astaquila**: halves only Client's `alcohol_current`
  (`floor(v/2)`); Host is unchanged. The mixed Astaquila degree is the halved
  Client value.
- **Rule 11 Demon's Decree**: inverts drinking alcohol for Client only; Host
  drinks normally.
- **Rule 12 Last Call**: only Client is protected by the overkill-only finish
  rule (non-overkill bust resets to `alcohol_max - 6`); Host busts normally.
- **Rule 14 Femme's Blessing**: compares Host drank degree against Client
  degree; Host is penalized `alcohol_max = max(1, alcohol_max - 10)` whenever
  Host degree `<=` Client degree (including ties). Client is never penalized.

## 7. Match outcomes

Mode B uses the same `MatchOutcome` enum as Mode A: Client bust while Host
survives -> `HostWin`; Host bust while Client survives -> `ClientWin`; both
bust -> `Draw`. No LP field or LP mutation exists anywhere in DuelCore.
