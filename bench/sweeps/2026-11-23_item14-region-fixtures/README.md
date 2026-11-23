# Plan item 14 / roadmap step 24: saved evidence, synthetic fixtures and executable oracle (2026-11-23)

Prerequisite-independent fixture and oracle work for plan item 14 (region rip-up and re-negotiation;
roadmap step 24). This artifact recovers the saved item-24 and completeness-gaps net-level evidence
for `interf_u` and `StickHub` (`+1V8` / `+3.3V`), maps it to minimal clean-room synthetic
reproductions, and provides an executable oracle checking exact clearances, router `self_check`
invariants, physical electrical connectivity, preservation of unchanged copper outside the region,
and byte-identical rollback of losing attempts.

**Deferred by design:** regional search policy, routing comparison, baseline changes, and 29-board
qualification remain deferred until roadmap step 18 (plan item 39) resolves its follow-up. No
router code under `src/` or `include/` is modified, no PC timing slot was used, and no private
sources or third-party board files are included.

## Step 18 handoff context (PR #106, `82c76aeb`)

PR #106 (`82c76aeb4a463690868d67206a28671db0d714b9`, `bench/sweeps/2026-11-23_item39-budget-audit/step18.md`,
unmerged on `main`) rejected the hosted 20M repair / 16M final-pass reserve as a default (`video`
`1347 -> 1352`, `+5.2471%` expansions exceeding the 5% full-gate bound; `coldfire` `517 -> 518`,
`+3.5830%`; zero new DRC on all 8 demos). On both `interf_u` (`198/200`, `57,178,706` expansions)
and `StickHub` (`224/226`, `6,632,984` expansions), control and reserve session bodies and native
scores agree identically, confirming the exact four open edges that bound step 24's first regions:

1. `interf_u`, `/DONE` (`U8-20 <-> U9-L11`)
2. `interf_u`, `/MA10` (`U5-23 <-> U9-C9`)
3. `StickHub`, `+1V8` (`U1-25 <-> U1-28`)
4. `StickHub`, `+1V8` (`U1-28 <-> C13-1`)

PR #106's archives and supplemental worker run remain in PR #106 and are not duplicated here.

## Recovered net-level evidence (verified from saved repository artifacts)

All figures below are cross-checked programmatically against their saved repository sources by
[tests/python/test_item14_evidence.py](../../../tests/python/test_item14_evidence.py) and indexed
with LF-normalized SHA-256 digests in [evidence.json](evidence.json).

### 1. `interf_u` (`198/200` routed, 0 new DRC, `400 µm` track, `254 µm` clearance, `158.75 µm` grid)

Sources:
- [pc/0006](../../history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json)
- [item 24 differential study](../2026-11-23_item24-differential-study/README.md) (`compare/interf_u__hyperroute_vs_pcb-routing.md`, `compare/interf_u__hyperroute_vs_fastroute.md`, `legality/t1_interf_u_pcb-routing.json`, `legality/t1_interf_u_fastroute.json`, `legality/e_tests.json`, `legality/route_and_margin_summary.json`)
- [completeness gaps](../2026-11-22_completeness-gaps/README.md) (`causes/interf_u.causes.json`, `runs/default_interf_u.route.json`, `seeded/interf_u.result.json`)

| Net | Pads | Explain blockers (cells / reverse) | Reference routes (`pcb-routing` / `fastroute`) | Fixed-grid `T1` (`158.75 µm`) | Saved `E` & seeded controls |
|---|---|---|---|---|---|
| `/DONE` | `U8-20`–`U9-L11` | `U9-L11`: `7` / `8` cells (`135.846 mm`, 4 vias): `/SEL_LPT` (`5/6`), `/PC-A2` (`2/1`), `/D1` (`0/1`) | `130.4 mm`, 6 vias / `54.0 mm`, 0 vias (`top_copper`) | `1/1` (`ex_v=0`) in both; `2/2` together | `done_blockers` (`/DONE`, `/SEL_LPT`, `/PC-A2`): **`199/200`, 0 DRC** (`1.89M` exp) |
| `/MA10` | `U5-23`–`U9-C9` | `U9-C9`: `81` / `90` cells (`64.803 mm`, 0 vias): `/OE-` (`42/46`), `GND` (`26/30`), `/MA0` (`13/13`), `/MA13` (`0/1`) | `60.1 mm`, 0 vias (`top_copper`) / `71.2 mm`, 0 vias (`top_copper`), moving `/OE-`, `/MA0`, `/CS1-` to `bottom_copper` | `1/1` (`ex_v=0`) in both; `2/2` together | `ma10_blockers` (4 nets) & `both_12nets` (12 nets): single default order still leaves `/MA10` open (`199/200`, 0 DRC); seeded `/DONE,/MA10` fixed first drops board to **`192/200`** (`8` open) |

### 2. `StickHub` (`224/226` KiCad / `231/233` router, 0 new DRC, `150 µm` track/clearance, `71.4286 µm` grid)

Sources:
- [pc/0006](../../history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json)
- [item 24 differential study](../2026-11-23_item24-differential-study/README.md) (`compare/StickHub__hyperroute_vs_pcb-routing.md`, `compare/StickHub__hyperroute_vs_fastroute.md`, `legality/t1_fixed_grid.json`, `legality/e_tests.json`, `legality/route_and_margin_summary.json`)
- [completeness gaps](../2026-11-22_completeness-gaps/README.md) (`causes/StickHub.causes.json`, `runs/default_StickHub.route.json`, `seeded/StickHub.result.json`)

- **Open connections:** `+1V8` `U1-25`–`U1-28` and `U1-28`–`C13-1` at the `0.5 mm`-pitch LQFP-48 corner (`U1` pins `25` and `28` are `+1V8`; pin `26` between them is `+3.3V`; capacitors `C4`, `C5`, `C13` sit outside).
- **Explain blockers:** both `U1-28` (`3.764 mm`, 0 vias) and `C13-1` (`5.683 mm`, 0 vias) hit the same `6` cells (`6` reverse) of `+3.3V`.
- **Reference comparison:** `pcb-routing` routes `+1V8` cleanly (`225/226`, 0 DRC, leaving `/U1D+` which HyperRoute routes cleanly); `fastroute` routes `+1V8` (`225/226`, leaving `/U5D-`) with `109` illegal `< 0.15 mm` `track_width` violations.
- **Fixed-grid `T1` (`71.4286 µm`) inside `pcb-routing`'s board:** routes `+1V8` `5/7`, including both missed corner links (`U1-25`–`U1-28`, `U1-28`–`C13-1`); `U1-21` and `C12-1` remain statically boxed in under `+10 µm` existing-copper margin.
- **Saved negative controls proving rollback is mandatory:**
  - `e_tests.json` `plus3v3` (`+1V8`, `+3.3V`) and `corner5` (`+1V8`, `+3.3V`, `/U1D+`, `/U1D-`, `+5V`) both **regress** from `231/233` (`2` open) to `230/233` (`3` open, 0 DRC) under single default-order rerouting.
  - `seeded/StickHub.result.json` (routing `+1V8` first `7/7` and fixing it) regresses to `222/226` (`4` open, `13` solder-mask bridge violations, boxing in `+3.3V` `C5-1` and `U1-26`).

## Minimal license-safe synthetic reproductions and executable oracle

Implemented in clean-room AGPL-3.0-or-later C++ using `tests/fixtures.hpp` and `tests/route_checks.hpp` (no copied third-party board files, no KiCad dependency):

- **Oracle (`tests/region_oracle.hpp`):**
  - `krtest::copper_connections_routed()` counts exact physical electrical connections among on-board pads for both complete and partial nets, complementing `krtest::copper_connected()`.
  - `krtest::snapshot_net_copper()` captures canonical routed + kept-existing copper per net.
  - `krtest::evaluate_region_oracle()` enforces:
    1. `verify_routes() == empty` and `nets_dropped_by_verifier == 0`.
    2. `work.self_check.failures() == 0` when `RouterOptions::self_check` is enabled.
    3. Physical electrical connectivity matching reported connections on every net (`copper_connected()` for complete nets, `copper_connections_routed() >= connections_routed` for all nets).
    4. Exact copper and routed-count preservation on every net outside `region_nets`.
    5. Strict reported + physical improvement for `AcceptImprovement`, or exact all-net copper equality and byte-identical `.ses` session text for `RollbackUnchanged`.
- **Fixtures and controls (`tests/test_region_fixtures.cpp`):**
  1. `interf_u_done_spec`: 2-layer `400/254 µm` (`158.75 µm` grid) multi-blocker pocket rip-up (`DONE_SYN` blocked by `BLK_A` on `F.Cu` and `BLK_B` on `B.Cu`, plus `BYSTANDER`). Negative controls show moving only one blocker fails; positive control moves both together with `BYSTANDER` untouched.
  2. `interf_u_ma10_spec`: 2-layer `400/254 µm` (`158.75 µm` grid) `F.Cu` bus corridor (`MA10_SYN` blocked by `BUS_OE` and `BUS_MA0`, plus `BYSTANDER`). Negative controls show moving one blocker fails; positive control flips both to `B.Cu` (0 vias on `MA10_SYN`) with `BYSTANDER` untouched.
  3. `stickhub_corner_spec`: 2-layer `150/150 µm` (`71.4286 µm` grid) `0.5 mm` pitch 3-pin alternating QFP row with outside capacitors `C4`, `C5`, `C13` and `BYSTANDER`. Reproduces the `+3.3V` F.Cu cut-off baseline (`4/6`), the seeded `+1V8`-first box-in negative control (`4/6`, mirroring `seeded/StickHub.result.json`), the default-stall single-order negative control (`5/6`, mirroring `e_tests.json` `plus3v3`), and the non-stalling joint positive control (`6/6`, `+3V3_SYN` via escape, `BYSTANDER` untouched).
  4. `rollback_impossible_spec`: 1-layer walled planar crossing (`OUTSIDE`, `BLOCKER`, `BLOCKED`) verifying byte-identical rollback on losing attempts and oracle rejection of non-improving mutations.
  5. Explicit oracle negative controls injecting a dropped via, over-reported partial connectivity, regional clearance short, outside-region wire drift, removed kept fixed wire, incomplete rollback, verifier-dropped net, and `self_check` failure.
  6. Cross-thread (`threads=1` vs `threads=4`) and `self_check` determinism across all four fixtures.
