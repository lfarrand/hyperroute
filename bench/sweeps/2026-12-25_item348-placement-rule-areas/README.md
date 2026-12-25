# Plan Item 348: KiCad placement rule areas as block regions

Date: 2026-12-25
Base commit: `6bd19235`
Tools: GCC 13.3.0 (`-O3 -DKR_WERROR=ON`), KiCad `10.0.9`, WSL2 (PC in use, no speed claims)

## 1. Benchmark corpus census (29 boards)

HyperRoute checked all 29 benchmark boards (8 KiCad demos and 21 `bench/corpus/krt` boards) with
`--check-floorplan` and `--rule-areas soft`.

| Suite | Total boards | Boards with active placement rule areas | Boards with 0 active areas |
| --- | ---: | ---: | ---: |
| KiCad 10.0.9 demos | 8 | 1 (`multichannel_mixer-unrouted`, 4 areas) | 7 |
| `bench/corpus/krt` | 21 | 0 (6 have disabled `enabled no` areas) | 21 |
| **Total** | **29** | **1** | **28** |

Active areas on `multichannel_mixer-unrouted`:

| Area | Source | Side | Matched parts | Area (mm^2) | Courtyard sum (mm^2) |
| --- | --- | --- | ---: | ---: | ---: |
| `auto-placement-area-/CH1/` | `sheet:/CH1/` | `both` | 26 | 1647.99 | 1574.47 |
| `auto-placement-area-/CH2/` | `sheet:/CH2/` | `both` | 26 | 7900.02 | 1574.47 |
| `auto-placement-area-/CH3/` | `sheet:/CH3/` | `both` | 26 | 1647.99 | 1574.47 |
| `auto-placement-area-/CH4/` | `sheet:/CH4/` | `both` | 26 | 1647.99 | 1574.47 |

## 2. Kill-criterion evaluation on `multichannel_mixer-unrouted`

Kill criterion: "If `soft` loses connections on two or more boards, make `off` the default and
record the result."

Each run used `--place <mode> --place-rounds 1 --rule-areas <mode>` and KiCad `10.0.9` DRC on the
written `.kicad_pcb`.

| Placement mode | `--rule-areas` | Exit | Verdict | Routed | Verifier violations | Vias | Length (mm) | Outside parts | KiCad DRC total (unconnected) |
| --- | --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | --- |
| `missing` | `off` | 3 | `uncorrectable` | 200/200 | 0 | 52 | 2269.75 | 0 | 602 (1) |
| `missing` | `soft` | 3 | `uncorrectable` | 200/200 | 0 | 50 | 1990.78 | 11 | 548 (1) |
| `missing` | `hard` | 1 | `invalid_input` | - | - | - | - | - | refused: CH1 overfull for through-hole parts |
| `all` | `off` | 0 | `converged` | 200/200 | 0 | 154 | 3404.39 | 0 | 1136 (1) |
| `all` | `soft` | 0 | `converged` | 200/200 | 0 | 93 | 2493.95 | 21 | 1134 (1) |
| `all` | `hard` | 1 | `invalid_input` | - | - | - | - | - | refused: CH1 overfull for through-hole parts |

**Verdict:** `soft` lost **0 connections** on **0 boards** across all 29 benchmark boards. On
`multichannel_mixer-unrouted`, `soft` kept 200/200 routed connections with 0 verifier violations, cut
wirelength by 278.97 mm (-12.3%) under `--place missing` and 910.44 mm (-26.7%) under `--place all`,
and cut vias from 52 to 50 (`missing`) and from 154 to 93 (`all`). All 28 remaining boards have 0
active placement rule areas. The Kill criterion did not trigger, so `soft` remains the default.

## 3. Live KiCad 10.0.9 custom-rule agreement

Automated suite: `tests/python/test_placement_rule_areas_348.py` (`KR_REQUIRE_LIVE=1`).

- `sheet` source with nested child sheet (`/Power/Sub/Leaf/` matching `/Power/`, `/Power2/`
  excluded) and concave L-shaped polygon: HyperRoute and KiCad `10.0.9` `!A.insideArea('area_sheet')`
  named the exact same outside parts (`['R_out_notch', 'R_out_side']`) before placement and `[]`
  after `--rule-areas hard`.
- `component_class` source on bottom side (`B.Cu`) with multi-class footprint: exact match
  (`['C_out_front', 'C_out_xy']` before placement, `[]` after `--rule-areas hard` with movable parts
  flipped to `B.Cu`).
- `group` source on both sides (`F.Cu` and `B.Cu`): exact match (`['U_out']` before placement, `[]`
  after `--rule-areas hard`).
- Real demo `multichannel_mixer-unrouted`: exact agreement on all 96 footprints that have a
  courtyard across all four T-shaped areas under `--place missing` and `--place all`. Eight radial
  capacitors (`C5`, `C13`, `C14`, `C22`, `C23`, `C31`, `C32`, `C40`, footprint
  `Capacitors THD:CAPPRB254-500X840`) have no `F.CrtYd` courtyard; KiCad `!A.insideArea(...)` flags
  footprints without a courtyard as outside even inside the polygon, while HyperRoute falls back to
  the footprint anchor.

## 4. Byte-identity verification on boards without active placement rule areas

Tested with `--place all --place-only --rule-areas off|soft|hard`:

| Board | Disabled placement areas | Exit | `.kicad_pcb` byte-identical | Report JSON byte-identical |
| --- | ---: | ---: | --- | --- |
| `pic_programmer` | 0 | 0 | yes | yes |
| `ecc83-pp` | 0 | 0 | yes | yes |
| `StickHub` | 0 | 3 | yes | yes |
| `tigard` | 3 | 0 | yes | yes |
| `watchy` | 5 | 3 | yes | yes |
