# Item 94. Escape lanes, clear paths and GND on 20 December 2026

This screen used `main` at `5db29eb5`. The PC was in use. The results give no speed comparison.

The AMD Ryzen 9 9950X3D2 ran WSL Ubuntu on ext4 with ordinary pages.
The build used Clang 18.1.3 (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`).
The checks used KiCad 10.0.9. See the [full results](results.json).

## 1. Escape lanes

The planner can discard the lane plan if a BGA and a connector share a net and no BGA reaches half coverage.
The report gives `mixed_escape_rollback`. On all three boards, one and four threads gave identical sessions.
After import, KiCad found no new DRC violations or class width errors.

| Board | Mode | KiCad routed | Vias | Track (mm) | Expansions | New DRC | `1t == 4t` | Matches default |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `glasgow_revC` | default | 745/811 | 279 | 3598.5 | 221,876,514 | 0 | — | baseline |
| `glasgow_revC` | `--escape-lanes` | 745/811 | 279 | 3598.5 | 221,876,514 | 0 | Pass | Yes (`8d241cb23ec9`) |
| `orangecrab_ext_pll` | default | 548/735 | 146 | 1544.3 | 249,558,079 | 0 | — | baseline |
| `orangecrab_ext_pll` | `--escape-lanes` | 548/735 | 146 | 1544.3 | 249,558,079 | 0 | Pass | Yes (`69f5cc7e0351`) |
| `splitflap_driver` | default | 201/201 | 96 | 2546.1 | 9,764,432 | 0 | — | baseline |
| `splitflap_driver` | `--escape-lanes` | 201/201 | 132 | 3025.5 | 31,499,625 | 0 | Pass | Active control (119 lanes, 89 used, 54 escape vias) |

## 2. Post-smoothing clear-path recovery and bounded `B.Cu` GND co-negotiation

The router tries two optional passes after `pull_tight` and `finish_escapes`.
`ImprovementGate` checks exact clearance and the previous pad connections.

- `--post-smooth-recovery` tries direct routes and local gaps. The report gives the counts in `clear_path_recovery`.
- `--gnd-conegotiate` moves GND copper on the bottom layer only if the signal needs that space. The report gives the counts in `gnd_conegotiate`.

These passes are independent of the passes in items 41, 82 and 98.

| Board | Mode | KiCad routed | Vias | Track (mm) | Recovery exp | New DRC | `1t == 4t` | Outcome |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `StickHub` | default | 222/226 | 50 | 520.4 | 0 | 0 | — | 4 open (`+1V8` ×2, `/U3D-`, `/U7D-`) |
| `StickHub` | `--post-smooth-recovery` | **223/226** | 50 | 521.9 | 3,017 | 0 | Pass | **+1** direct hit on `+1V8` (`0` vias added, `gate_accepted=1`) |
| `StickHub` | `--gnd-conegotiate` | 222/226 | 50 | 520.4 | 28,681 | 0 | Pass | 36 `B.Cu` `GND` segments. `/U3D-` still blocked by `/U3D+` |
| `StickHub` | `--post-smooth-recovery --gnd-conegotiate` | **223/226** | 50 | 521.9 | 35,250 | 0 | Pass | **+1** from post-smooth recovery. `0` false GND attributions |
| `StickHub` | `--conflict-repair --post-smooth-recovery` | **224/226** | 51 | 529.7 | 657 | 0 | — | **+2**. Item 82 closes `/U7D-`. Recovery closes `+1V8`. |
| `interf_u` | default | 198/200 | 86 | 4697.7 | 0 | 0 | — | 2 open (`/DONE`, `/PC-A5`) |
| `interf_u` | `--post-smooth-recovery` | 198/200 | 86 | 4697.7 | 9,812 | 0 | Pass | No single-net clear path |
| `interf_u` | `--gnd-conegotiate` | 198/200 | 86 | 4697.7 | 26,300 | 0 | Pass | 5 `bottom_copper` `GND` segments. `/DONE` still blocked by `/LED1` |
| `interf_u` | `--post-smooth-recovery --gnd-conegotiate` | 198/200 | 86 | 4697.7 | 36,112 | 0 | Pass | Both opens need two blocking nets moved together |

Synthetic tests in `tests/test_escape_lanes.cpp` check direct paths, gaps and vias between layers.
The GND tests include a detour on one layer and a bridge with two vias.
The tests check clearance, pad connections and session bytes with one and four threads.

## 3. Audit of `orangecrab_ext_pll` whole-net rip-up limit and C12 defaults

The review used `src/router_negotiate.cpp` and the [16 December C12 results](../2026-12-16_phase-p-c12-m2-qualification/README.md).
All three options stay off by default.

- `--prune-unroutable` limits whole-net rip-up after three failures or four consecutive conflicts.
  On OrangeCrab, 34 BGA and HyperRAM nets reached this limit.
  The router kept partial routes that restricted the escape order. The count decreased from 547 to 539 of 735.

- `--via-renegotiate` made 41 attempts. It used the 1.6× limit 17 times and kept no changes.
  The count stayed at 3,172 vias. The router used 157.2 million more expansions (3.08%).

- `--pass-rollback` increased the count on `haasoscope_pro_max_test` from 334 to 341 of 544.
  The router selected the best result at the end of negotiation. It used 0.14% more expansions.
  No board lost a connection or had a new DRC violation.

## 4. Work left

Repeat the checks on all 29 boards in an exclusive Step M2 session.
Check session bytes with one thread and multiple threads. Check for zero new KiCad 10.0.9 DRC violations.
Record both suites before a decision on defaults or removal of `--via-renegotiate`.
