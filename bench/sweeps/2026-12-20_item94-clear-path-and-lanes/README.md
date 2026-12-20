# Item 94: Escape-lane guard, post-smoothing clear-path recovery, bounded B.Cu GND co-negotiation, and C12 audit

**Label:** `screen, PC in use` (no wall-clock speed claims).
**Date:** 20 December 2026.
**Host:** AMD Ryzen 9 9950X3D2 (WSL Ubuntu `ext4`, ordinary pages).
**Compiler:** Clang 18.1.3 (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`).
**KiCad:** `10.0.9`.
**Base `main`:** `5db29eb5`.

All optional switches (`--escape-lanes`, `--post-smooth-recovery`, `--gnd-conegotiate`, `--via-renegotiate`, `--prune-unroutable`, and `--pass-rollback`) stay off by default so default routing stays byte-identical. Full data are in [results.json](results.json).

## 1. Escape-lane guard after merge with `main` (`--escape-lanes`)

`src/escape_lanes.cpp` keeps `mixed_escape_rollback` so fixed connector lanes and partial guides do not block nets when a shared-net BGA falls below half coverage. All three boards pass KiCad `10.0.9` session import and DRC with zero new violations, zero class-width issues, and byte-identical `1t == 4t` sessions.

| Board | Mode | KiCad routed | Vias | Track (mm) | Expansions | New DRC | `1t == 4t` | Matches default |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `glasgow_revC` | default | 745/811 | 279 | 3598.5 | 221,876,514 | 0 | — | baseline |
| `glasgow_revC` | `--escape-lanes` | 745/811 | 279 | 3598.5 | 221,876,514 | 0 | Pass | Yes (`8d241cb23ec9`) |
| `orangecrab_ext_pll` | default | 548/735 | 146 | 1544.3 | 249,558,079 | 0 | — | baseline |
| `orangecrab_ext_pll` | `--escape-lanes` | 548/735 | 146 | 1544.3 | 249,558,079 | 0 | Pass | Yes (`69f5cc7e0351`) |
| `splitflap_driver` | default | 201/201 | 96 | 2546.1 | 9,764,432 | 0 | — | baseline |
| `splitflap_driver` | `--escape-lanes` | 201/201 | 132 | 3025.5 | 31,499,625 | 0 | Pass | Active control (119 lanes, 89 used, 54 escape vias) |

## 2. Post-smoothing clear-path recovery and bounded `B.Cu` GND co-negotiation

`src/clear_path_recovery.cpp` adds two independent opt-in passes after `pull_tight` and `finish_escapes`, each gated by `ImprovementGate` with exact `verify_routes_raw` and connected pad-pair preservation:

- `--post-smooth-recovery` (`phase("post-smooth recovery")`, JSON `clear_path_recovery`): tries exact-clearance direct and local-slot routes for open connections after smoothing frees corner clearance. This pass is separate from item 41's post-via recovery and item 98's poured-layer narrow-gap recovery.
- `--gnd-conegotiate` (`phase("gnd co-negotiate")`, JSON `gnd_conegotiate`): lifts one blocking bottom-layer (`B.Cu` or `bottom_copper`) `GND` segment in a bounded window, routes a trapped open connection that actually needs the freed clearance, and reroutes the lifted `GND` segment cleanly without losing any connected `GND` pad pair. This pass is separate from item 82's `--conflict-repair`.

| Board | Mode | KiCad routed | Vias | Track (mm) | Recovery exp | New DRC | `1t == 4t` | Outcome |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `StickHub` | default | 222/226 | 50 | 520.4 | 0 | 0 | — | 4 open (`+1V8` ×2, `/U3D-`, `/U7D-`) |
| `StickHub` | `--post-smooth-recovery` | **223/226** | 50 | 521.9 | 3,017 | 0 | Pass | **+1** direct hit on `+1V8` (`0` vias added, `gate_accepted=1`) |
| `StickHub` | `--gnd-conegotiate` | 222/226 | 50 | 520.4 | 28,681 | 0 | Pass | 36 `B.Cu` `GND` segments tested; `/U3D-` still blocked by `/U3D+` |
| `StickHub` | `--post-smooth-recovery --gnd-conegotiate` | **223/226** | 50 | 521.9 | 35,250 | 0 | Pass | **+1** from post-smooth recovery; `0` false GND attributions |
| `StickHub` | `--conflict-repair --post-smooth-recovery` | **224/226** | 51 | 529.7 | 657 | 0 | — | **+2** additive: item 82 closes `/U7D-`, post-smooth closes `+1V8` |
| `interf_u` | default | 198/200 | 86 | 4697.7 | 0 | 0 | — | 2 open (`/DONE`, `/PC-A5`) |
| `interf_u` | `--post-smooth-recovery` | 198/200 | 86 | 4697.7 | 9,812 | 0 | Pass | No single-net clear path |
| `interf_u` | `--gnd-conegotiate` | 198/200 | 86 | 4697.7 | 26,300 | 0 | Pass | 5 `bottom_copper` `GND` segments tested; `/DONE` still blocked by `/LED1` |
| `interf_u` | `--post-smooth-recovery --gnd-conegotiate` | 198/200 | 86 | 4697.7 | 36,112 | 0 | Pass | Both opens need two blocking nets moved together |

Synthetic Catch2 tests in `tests/test_escape_lanes.cpp` (`Item 94: ...`) verify direct U-jog recovery, multi-bend slot A* recovery, cross-layer via-bridge recovery, single `B.Cu` `GND` same-layer detour, `bottom_copper` multi-segment `GND` split with 2-via bridge over `top_copper`, strict separation from clear paths, `verify_routes().empty()`, `copper_connected()` on every net (including `GND`), and `1t == 4t` byte-identity.

## 3. Audit of `orangecrab_ext_pll` whole-net rip-up limit and C12 defaults

Audit of `src/router_negotiate.cpp` (`--prune-unroutable`, lines 2048, 2132, and 2964–3029) and the [16 December 2026 C12 29-board qualification](../2026-12-16_phase-p-c12-m2-qualification/README.md):

1. **Why `--prune-unroutable` lost 8 connections on `orangecrab_ext_pll` (`547 -> 539/735`):** In `src/router_negotiate.cpp`, `--prune-unroutable` sets `cap_whole_ripup_[u] = 1` when an incomplete net hits either `kMaxFailingWholeRipups` failing passes (`fail_whole_ripups[u] >= 3`, line 2992) or four consecutive conflict passes (`prune_conflict_streak[u] >= 4`, line 3020). Once capped, `route_pass` forces partial rerouting with `clean_seed(..., /*need_conflict=*/false)` (lines 2048 and 2138). On `orangecrab_ext_pll`, 34 dense BGA and HyperRAM nets hit this cap while other nets still cross their escape channels; freezing their clean partial trunks early locks out alternative BGA escape orders and drops 8 connections. Because `--prune-unroutable` fails the zero-regression gate on `orangecrab_ext_pll`, it stays off by default.
2. **Why `--via-renegotiate` stays off by default:** Across all 29 boards in the 16 December C12 qualification, `--via-renegotiate` ran 41 attempts (17 fallbacks to `1.6x`) with `0` commits, `0` vias removed (`3,172 -> 3,172`), `+0` routed connections, and `+3.08%` wasted expansions (`+157.2M`). It remains off by default and is a candidate for removal during item 94 task 4's exclusive 29-board qualification.
3. **Why `--pass-rollback` stays off by default pending task 4:** Across all 29 boards in the 16 December C12 qualification, `--pass-rollback` gained `+7` KiCad-verified connections (`haasoscope_pro_max_test` `334 -> 341/544`) with `0/29` regressions, `0/29` new DRC, `+0.14%` expansions, and `0` mid-negotiation rollbacks (all gains came from end-of-negotiation best-snapshot settlement). Its default stays unchanged until an exclusive-slot 29-board Step M2 session (task 4) qualifies it on the current `main` tree after items 41, 82, 98, and 94.

## 4. Work left for task 4 (exclusive PC slot)

Item 94 stays `in progress` because task 4 requires an exclusive-slot 29-board Step M2 session on Lee's PC (`--escape-lanes`, `--post-smooth-recovery`, `--gnd-conegotiate`, `--pass-rollback`, and `--via-renegotiate` removal check) with `1t == Nt` determinism, zero new KiCad `10.0.9` DRC violations, and updated benchmark records.
