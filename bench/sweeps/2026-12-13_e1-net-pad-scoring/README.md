# Step E1 (Plan item 50): 29-board whole-net and independent pad-connection reconciliation, 2026-12-13

`scores_29boards.json` records the full replay of `tools/connectivity_score.py` across all 29
benchmark boards (the 8 KiCad demos and the 21 KRT corpus boards), reconciled against KiCad 10.0.8's
native pad groups (`pcbnew` `GetConnectivity()` / `GetUnconnectedCount(False)` + DRC JSON reports)
and against records `pc/0015` and `krt-boards/0008`.

## Provenance and timing caveat

- **Router commit:** `25380761` (`origin/main` at branch creation; no C++ files changed in this PR).
- **Compiler:** Clang 24.0.0 (`C:/TheRock/build/lib/llvm/bin/clang++.exe`, `Release`, Ninja).
- **KiCad:** 10.0.8 (`C:/Program Files/KiCad/10.0/bin/python.exe` and `kicad-cli`).
- **Host:** AMD Ryzen 9 9950X3D2, Windows 11 Pro, routed with `--threads 4`.
- **Timing note:** Wall times are **not** speed evidence. The replay was generated on a machine under
  concurrent PC load solely to verify connectivity, pad-identity preservation, DRC attribution and
  reconciliation against KiCad's native pad groups.

## Scoring definitions

- **Fixed physical pad identities:** Every on-board copper pad is keyed deterministically by
  `(uuid, ref, pad_number, x_nm, y_nm, sorted_copper_layers)`. Unique KiCad pad UUIDs are used
  directly; shared UUIDs (such as copy-pasted footprints in `cap_chain.kicad_pcb`, 4 duplicate UUID
  groups) are disambiguated by reference, pad number, exact nm coordinates and copper layer set.
  Duplicate `(ref, pad_number)` pairs (found on 10 of the 29 boards) never collapse distinct physical
  pads, and nested `@N` pad aliases are resolved order-independently across all nets.
- **Denominator 1 — DRC-clean complete nets (`clean_complete / routable`):** A net with baseline
  connected component count `C0 >= 2` across its on-board physical pads counts as complete and
  DRC-clean iff all its on-board physical pads belong to a single connected component (`C1 == 1`),
  no baseline pad group was split, and zero new DRC violations touch that net (with zero unattributed
  board-wide new DRC violations).
- **Denominator 2 — Independent clean pad connections (`clean_connected / total`):** For each
  routable on-board net with `C0` baseline components and `C1` routed components, the denominator is
  `C0 - 1` (equal to `P - 1` when no pads pre-touch on the stripped baseline, invariant to ratsnest
  tree topology), raw connected is `max(0, C0 - C1)`, open is `C1 - 1`, and clean connected zeroes
  any net invalidated by a new DRC violation (`CLEAN_ATTRIBUTION_POLICY = "net"`).
- **Missing or timed-out sessions:** Execution status (`ok`, `missing_session`, `timed_out`,
  `failed`, `no_output`) is reported separately from routing quality, and non-`ok` runs score `0`
  against **both** full baseline denominators without shrinking the denominator.

## Suite totals and reconciliation

| Suite | Boards (clean complete) | Clean complete nets | Nets % | Clean indep. connections | Conns % | Opens | Shorts | New DRC | Vias | Wire (mm) | Discrepancies |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 8 KiCad demos | 8 (4) | 858/891 | 96.3 | 2,792/2,835 | 98.5 | 43 | 0 | 0 | 1,407 | 49,907.9 | 0 |
| 21 KRT boards | 21 (9) | 815/1,528 | 53.3 | 3,643/4,688 | 77.7 | 1,045 | 0 | 0 | 1,464 | 20,841.3 | 0 |
| **All 29 boards** | **29 (13)** | **1,673/2,419** | **69.2** | **6,435/7,523** | **85.5** | **1,088** | **0** | **0** | **2,871** | **70,749.2** | **0** |

All 29 boards passed every reconciliation check (`0` discrepancies):

- **Baseline independent connections == KiCad `GetUnconnectedCount(False)`** (after Plan item 36
  off-board exclusion): 29/29 exact.
- **Routed opens == KiCad `GetUnconnectedCount(False)`:** 29/29 exact.
- **Physical pad identities preserved** (no missing, added, moved or re-netted on-board pads): 29/29
  exact.
- **Agreement with `bench.py` and records `pc/0015` & `krt-boards/0008`** (connections, routed,
  opens, new DRC violations, vias, wire length): 29/29 exact (`0` mismatches).

Notable physical-pad edge cases exercised across the 29 real boards:

- **Duplicate pad UUIDs:** `cap_chain` (4 groups).
- **Duplicate `(ref, pad_number)` on distinct physical pads:** `ulx3s` (24), `watchy` (10),
  `kit-dev-coldfire-xilinx_5213` (9), `orangecrab_ext_pll` (9), `glasgow_revC` (8), `StickHub` (7),
  `video` (5), `rp2350_fpga_eensy_prePlane` (5), `tigard` (3), `esp_prog` (2).
- **Pre-connected baseline physical pad pairs** (`P - C0`, already touching copper on the stripped
  board): `glasgow_revC` (68), `tigard` (21), `rp2350_fpga_eensy_prePlane` (14),
  `orangecrab_ext_pll` (5), `ulx3s` (4) — 112 total.
- **Off-board connections excluded (Plan item 36):** `multichannel_mixer-unrouted` (40 connections;
  44 off-board pads; `rp2350_fpga_eensy_prePlane` also has 33 off-board pads with 0 off-board
  connections excluded).

## Per-board table (all 29 boards)

| board | status | clean nets | nets % | clean indep. conns | conns % | opens | shorts | new DRC | vias | wire (mm) | KiCad match |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | ok | 9/9 | 100.0 | 20/20 | 100.0 | 0 | 0 | 0 | 0 | 206.0 | exact |
| interf_u | ok | 108/110 | 98.2 | 197/200 | 98.5 | 3 | 0 | 0 | 88 | 4613.5 | exact |
| pic_programmer | ok | 34/34 | 100.0 | 125/125 | 100.0 | 0 | 0 | 0 | 5 | 1791.0 | exact |
| StickHub | ok | 44/45 | 97.8 | 224/226 | 99.1 | 2 | 0 | 0 | 51 | 500.4 | exact |
| multichannel_mixer-unrouted | ok | 63/63 | 100.0 | 160/160 | 100.0 | 0 | 0 | 0 | 41 | 1702.6 | exact |
| complex_hierarchy | ok | 50/50 | 100.0 | 112/112 | 100.0 | 0 | 0 | 0 | 0 | 1189.2 | exact |
| kit-dev-coldfire-xilinx_5213 | ok | 207/209 | 99.0 | 530/534 | 99.2 | 4 | 0 | 0 | 287 | 7772.5 | exact |
| video | ok | 343/371 | 92.5 | 1424/1458 | 97.7 | 34 | 0 | 0 | 935 | 32132.7 | exact |
| cap_chain | ok | 4/4 | 100.0 | 4/4 | 100.0 | 0 | 0 | 0 | 0 | 26.9 | exact |
| esp_prog | ok | 16/17 | 94.1 | 45/46 | 97.8 | 1 | 0 | 0 | 16 | 247.2 | exact |
| fb_t2q_fresh | ok | 40/59 | 67.8 | 120/139 | 86.3 | 19 | 0 | 0 | 116 | 976.9 | exact |
| fb_t2q_human | ok | 35/59 | 59.3 | 115/139 | 82.7 | 24 | 0 | 0 | 78 | 825.8 | exact |
| fb_t2q_pairs | ok | 40/59 | 67.8 | 120/139 | 86.3 | 19 | 0 | 0 | 116 | 976.9 | exact |
| fb_t2q_pairs2 | ok | 38/59 | 64.4 | 118/139 | 84.9 | 21 | 0 | 0 | 103 | 839.9 | exact |
| flat_hierarchy | ok | 34/34 | 100.0 | 127/127 | 100.0 | 0 | 0 | 0 | 2 | 1713.1 | exact |
| glasgow_revC | ok | 161/226 | 71.2 | 701/811 | 86.4 | 110 | 0 | 0 | 308 | 3330.0 | exact |
| haasoscope_pro_max_test | ok | 26/228 | 11.4 | 258/544 | 47.4 | 286 | 0 | 0 | 74 | 1442.1 | exact |
| lvds_converter_dualclk | ok | 14/14 | 100.0 | 54/54 | 100.0 | 0 | 0 | 0 | 21 | 398.8 | exact |
| orangecrab_ext_pll | ok | 40/154 | 26.0 | 521/735 | 70.9 | 214 | 0 | 0 | 131 | 1297.1 | exact |
| qfn_csi_underpad_diff | ok | 4/4 | 100.0 | 4/4 | 100.0 | 0 | 0 | 0 | 3 | 74.2 | exact |
| qfn_diffpair_escape | ok | 1/1 | 100.0 | 1/1 | 100.0 | 0 | 0 | 0 | 0 | 0.3 | exact |
| qfn_interior_pads | ok | 2/2 | 100.0 | 3/3 | 100.0 | 0 | 0 | 0 | 0 | 1.4 | exact |
| qfn_underpad_coupling | ok | 0/0 | 100.0 | 0/0 | 100.0 | 0 | 0 | 0 | 0 | 0.0 | exact |
| rp2350_fpga_eensy_prePlane | ok | 18/74 | 24.3 | 148/227 | 65.2 | 79 | 0 | 0 | 37 | 409.4 | exact |
| sonde_u | ok | 26/26 | 100.0 | 66/66 | 100.0 | 0 | 0 | 0 | 3 | 516.9 | exact |
| splitflap_driver | ok | 83/83 | 100.0 | 201/201 | 100.0 | 0 | 0 | 0 | 122 | 2505.5 | exact |
| tigard | ok | 62/85 | 72.9 | 267/290 | 92.1 | 23 | 0 | 0 | 105 | 1499.3 | exact |
| ulx3s | ok | 147/287 | 51.2 | 613/827 | 74.1 | 214 | 0 | 0 | 177 | 3224.4 | exact |
| watchy | ok | 24/53 | 45.3 | 157/192 | 81.8 | 35 | 0 | 0 | 52 | 535.2 | exact |
| **Total (29 boards)** | 29/29 ok | **1673/2419** | **69.2** | **6435/7523** | **85.5** | **1088** | **0** | **0** | **2871** | **70749.2** | **0 discrepancies** |

## False accepts and false refusals

### 1. Whole-board completion assertions on the 29 boards

Evaluating every board against a full-completion, zero-new-DRC, preserve-baseline-groups spec
(`intended_edit.required_complete_nets = all routable nets`, `preserve_existing_groups = True`,
`require_zero_new_drc = True`):

| Metric | Count | Cases |
|---|---:|---|
| `true_accept` | 13 | 4 demos (`ecc83-pp`, `pic_programmer`, `multichannel_mixer-unrouted`, `complex_hierarchy`), 9 KRT boards (`cap_chain`, `flat_hierarchy`, `lvds_converter_dualclk`, `qfn_csi_underpad_diff`, `qfn_diffpair_escape`, `qfn_interior_pads`, `qfn_underpad_coupling`, `sonde_u`, `splitflap_driver`) |
| `true_refusal` | 0 | — (all 29 corpus boards are feasible `expect_refusal=False` cases) |
| **`false_accept`** | **0** | none (zero new DRC violations and zero split baseline pad groups across all 29 boards) |
| **`false_refusal`** | **16** | 4 demos (`interf_u`, `StickHub`, `kit-dev-coldfire-xilinx_5213`, `video`), 12 KRT boards (`esp_prog`, `fb_t2q_fresh`, `fb_t2q_human`, `fb_t2q_pairs`, `fb_t2q_pairs2`, `glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll`, `rp2350_fpga_eensy_prePlane`, `tigard`, `ulx3s`, `watchy`) |

### 2. CopperBench-style fixture battery (recorded in `scores_29boards.json` and tested in `tests/python/test_connectivity_score.py`)

| Case | Expected | Outcome | False accept | False refusal | What it verifies |
|---|---|---|---:|---:|---|
| `fixture_unchanged_neighbour_clean` | accept | `true_accept` | 0 | 0 | Target net cleanly joined; neighbouring net copper untouched |
| `fixture_neighbour_mutated` | accept | `false_accept` | 1 | 0 | Mutating a protected neighbouring net is caught as a false accept |
| `fixture_expected_refusal_clean` | refuse | `true_refusal` | 0 | 0 | Impossible edit refused with 0 copper changes, 0 new DRC, target open |
| `fixture_refusal_emitted_illegal_copper` | refuse | `false_accept` | 1 | 0 | Emitting illegal copper / DRC error on an impossible case is caught as a false accept |
| `fixture_feasible_refused` | accept | `false_refusal` | 0 | 1 | Refusing a feasible edit is reported as a false refusal |
| `fixture_missing_session` | accept | `false_refusal` | 0 | 1 | Missing session counts `0/N` against both denominators and reports false refusal |

## Reproducing

```bash
python3 tools/connectivity_score.py score-bench \
  --bench-json D:/hr-work/e1-out/demos.json D:/hr-work/e1-out/krt.json \
  --artifacts-dir D:/hr-work/e1-out/demos D:/hr-work/e1-out/krt \
  --json bench/sweeps/2026-12-13_e1-net-pad-scoring/scores_29boards.json
```
