# The KRT boards: 1,045 open connections, cause by cause (2026-12-13)

Cause ledger for Step K1 of [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md): classifying every
open connection on the 21 boards of [bench/corpus/krt](../../corpus/krt/README.md) on current
`main`.

**Nothing here changes the router, and nothing here is a benchmark record or a measurement of
speed.** The run was made on Lee's PC while the machine was in use, and `--explain-unrouted` adds
diagnostic searches after routing, so wall times and expansion totals here are not speed evidence.
Historical record
[krt-boards/0008](../../history/krt-boards/0008_2026-12-13_pr-112-item-40-check-agreement-on-krt-boards_1e6664f.json)
remains untouched; this folder holds the cause ledger, and future KRT runs with
`--explain-unrouted` produce the same classification directly via `tools/gap_report.py`.

## Provenance and exact agreement with `krt-boards/0008`

- **Commit:** `25380761` (`main` at the start of Step K1; same router sources as `1e6664f` in
  `krt-boards/0008`).
- **Build:** Release build outside the clone (`Ninja`, `AMD clang version 24.0.0git`
  `522f87a2aede45bb5060a6a1972ac45945c07138`, target `x86_64-pc-windows-msvc`).
- **Environment:** Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), KiCad 10.0.8.
- **Commands:**

  ```bash
  "C:/Program Files/KiCad/10.0/bin/python.exe" tools/bench.py \
      --router D:/hr-work/k1-build/hyperroute.exe \
      --boards bench/corpus/krt \
      --explain-unrouted --route-timeout 1200 \
      --out D:/hr-work/k1-out --json D:/hr-work/k1-out/bench_krt.json \
      -- --threads 4

  "C:/Program Files/KiCad/10.0/bin/python.exe" tools/gap_report.py \
      D:/hr-work/k1-out \
      --boards bench/corpus/krt \
      --bench-json D:/hr-work/k1-out/bench_krt.json \
      --grouped \
      --json bench/sweeps/2026-12-13_k1-krt-cause-ledger/gaps_krt.json \
      --summary-json bench/sweeps/2026-12-13_k1-krt-cause-ledger/summary.json
  ```

- **Agreement with `krt-boards/0008`:** exact on all 21 boards — **3,643 / 4,688** connections
  routed (**1,045** open), **1,464** vias, **9** complete boards, and **0** new KiCad 10.0.8 DRC
  violations on every board (zero differences in routed count, connection count, vias, tracks, or
  new DRC violations on any of the 21 boards).

## 21-board cause table

Every one of the 1,045 KiCad-open connections is classified (**0** indeterminate, **0** reader
errors, **0** reverse-only, **0** cap/timeout, **0** off-board connections excluded).

Columns follow `tools/gap_report.py --grouped`:
- **stripped pour**: open connections on nets that had a copper pour zone in the original
  `bench/corpus/krt/*.kicad_pcb` file and were stripped before routing.
- **pad access**: non-pour opens due to `no-terminal` / `boxed-in` / `fine-pitch`.
- **congestion**: non-pour opens due to `congestion` / `no-blocker` / `reverse-only`.
- **cap / limit**: runs stopped early or timed out by the harness (`limit`).
- **other**: `reader` / `indeterminate`.
- **off-board / excl**: DRC edges touching an off-board pad / connections excluded by KiCad.

| board | routed | open | stripped pour | pad access (no-term / boxed / fine) | congestion (cong / no-blk / rev) | cap / limit | other (reader / indet) | off-board / excl |
|---|---|---|---|---|---|---|---|---|
| cap_chain | 4/4 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| esp_prog | 45/46 | 1 | 0 | 1 (1/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| fb_t2q_fresh | 120/139 | 19 | 0 | 0 (0/0/0) | 19 (18/1/0) | 0 | 0 (0/0) | 0/0 |
| fb_t2q_human | 115/139 | 24 | 0 | 0 (0/0/0) | 24 (7/17/0) | 0 | 0 (0/0) | 0/0 |
| fb_t2q_pairs | 120/139 | 19 | 0 | 0 (0/0/0) | 19 (18/1/0) | 0 | 0 (0/0) | 0/0 |
| fb_t2q_pairs2 | 118/139 | 21 | 0 | 0 (0/0/0) | 21 (11/10/0) | 0 | 0 (0/0) | 0/0 |
| flat_hierarchy | 127/127 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| glasgow_revC | 701/811 | 110 | 0 | 110 (0/85/25) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| haasoscope_pro_max_test | 258/544 | 286 | 0 | 286 (47/234/5) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| lvds_converter_dualclk | 54/54 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| orangecrab_ext_pll | 521/735 | 214 | 0 | 206 (33/128/45) | 8 (8/0/0) | 0 | 0 (0/0) | 0/0 |
| qfn_csi_underpad_diff | 4/4 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| qfn_diffpair_escape | 1/1 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| qfn_interior_pads | 3/3 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| qfn_underpad_coupling | 0/0 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| rp2350_fpga_eensy_prePlane | 148/227 | 79 | 0 | 74 (64/5/5) | 5 (5/0/0) | 0 | 0 (0/0) | 0/0 |
| sonde_u | 66/66 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| splitflap_driver | 201/201 | 0 | 0 | 0 (0/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| tigard | 267/290 | 23 | 0 | 23 (23/0/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| ulx3s | 613/827 | 214 | 0 | 213 (0/213/0) | 1 (1/0/0) | 0 | 0 (0/0) | 0/0 |
| watchy | 157/192 | 35 | 0 | 35 (34/1/0) | 0 (0/0/0) | 0 | 0 (0/0) | 0/0 |
| **total** | **3643/4688** | **1045** | **0** | **948 (202/666/80)** | **97 (68/29/0)** | **0** | **0 (0/0)** | **0/0** |

## Key findings: pours, caps, and pad access vs congestion

1. **Pad access accounts for 948 of 1,045 opens (90.7%); congestion accounts for 97 (9.3%).**
   Unlike the 8 KiCad demos (where fine-pitch QFP congestion dominates), KRT's gap is
   overwhelmingly static pad/package access (`boxed-in` 666 + `no-terminal` 202 = 868, or 83.1% of
   all opens) before multi-net congestion even begins.
2. **Stripped pours: 0 of 1,045 — because the incomplete KRT boards ship without zones.**
   Only two files in `bench/corpus/krt/` carry copper pour zones at all (`flat_hierarchy` and
   `sonde_u`, both `GND`), and both routed 100% complete (`127/127` and `66/66`) even with pours
   stripped. None of the 12 incomplete boards has a copper pour zone in its source `.kicad_pcb`
   (KRT shipped them pre-plane; `rp2350_fpga_eensy_prePlane` says so in its filename).
   As a secondary lens on the 6 multi-layer boards built for planes, **249 of the 1,045 opens
   (23.8%)** sit on power/ground-named rails (`GND`, `+1V2`, `+2V5`, `+3V3`, `/fpga_ddr/VDDQ`,
   `P1.1V`, `P1.35V`, `P2.5V`, `/sheetHyperRAM/RAM_VDD`, etc.): `haasoscope_pro_max_test` 80,
   `orangecrab_ext_pll` 76, `glasgow_revC` 39, `ulx3s` 29, `rp2350_fpga_eensy_prePlane` 21,
   `watchy` 4. Those stay under their objective physical cause (`pad_access` / `congestion`)
   because no zone was stripped from the input file, while showing how much plane fanout would
   matter on these designs.
3. **Runs cut short by cap/timeout: 0 of 1,045.**
   No board hit `--route-timeout 1200` and no board set `stopped_early: true`. Internal
   negotiation/repair work budgets did stop early on the four `fb_t2q_*` boards (and repair on
   `glasgow_revC`), which shows up directly as the **29 `no-blocker`** connections on `fb_t2q_*`.
4. **Reverse-only: 0 of 1,045.**
   PR #112 (item 40, check agreement) eliminated `reverse-only` across the KRT suite as well as
   the demos.

## Priority ranking of leading KRT causes (for Step K2)

Ordered by number of open connections held:

| Rank | Cause | Opens | Share | Culprit boards | Root mechanism & representative nets / pads |
|---:|---|---:|---:|---|---|
| 1 | **`boxed-in`** (static escape blocked) | **666** | 63.7% | `haasoscope_pro_max_test` (234), `ulx3s` (213), `orangecrab_ext_pll` (128), `glasgow_revC` (85), `rp2350_fpga_eensy_prePlane` (5), `watchy` (1) | **633 of 666 (95.0%)** belong to nets on BGA footprints (`haasoscope` `U1`/`U3` 234/234, `ulx3s` `U1` 213/213, `orangecrab` `U3`/`U4` 128/128, `glasgow_revC` `U30` 58/85). All four boards ran at 100 µm grid with 200 µm track width, 200 µm clearance, and 600/300 µm vias (`haasoscope`, `ulx3s`, `orangecrab` ship no `.kicad_pro`, so KiCad exported its 0.2/0.2 mm defaults; `glasgow_revC`'s `.kicad_pro` also sets 0.2/0.2 mm and 600/300 µm vias). Interior BGA balls have no legal path or via escape through neighbouring balls even on an empty board. Remaining 33: `glasgow_revC` ESD arrays `D20`–`D23` and `J1`/`J5` (27, e.g. `/xVBUS` on `J1-A9`/`FB1-1`/`TP13-1`), `rp2350` (5: `U2-A6`, `U5-6`, `U7-3`, `R11-1`, `U8-33@1`), `watchy` (1: `C25-1` on `Net-(J3-Pin_20)`). Representative BGA opens: `haasoscope` `GND` at `U1-G10`/`U1-T10`, `ulx3s` `GND` at `U1-M2`/`U1-D4`, `orangecrab` `RAM_D12` at `U3-J16`, `glasgow_revC` `/SCL` at `U30-H9`. |
| 2 | **`no-terminal` (grid / pad clearance)** | **199** | 19.0% | `rp2350_fpga_eensy_prePlane` (64), `haasoscope_pro_max_test` (47), `orangecrab_ext_pll` (33), `watchy` (32), `tigard` (23) | Router reports `no legal grid terminal (try a finer --grid-um)` on the 100 µm grid under default 200/200 µm rules (none of these five boards ships a `.kicad_pro`). Concentrated on fine-pitch QFNs, WLCSP/BGA packages, and 0402 resistor networks: `rp2350` `U6` (35, e.g. `+3V3` `U6-11`), `U2` (19, `U2-B2`), `J1` (5); `haasoscope` `U2` (47, e.g. `GND` `U2-26`); `orangecrab` `U7`/`U8`/`RN3`–`RN10` (33, e.g. `GND` `U8-4`, `RN9-2`); `watchy` `U4` (27, `+3V3` `U4-20`), `U6` (3), `U1` (2); `tigard` `RN1`–`RN6` (all 23, e.g. `/BD1` `RN1-7`). Off-grid / finer-pitch terminal placement (Step R4) or neck-down at fine-pitch pads directly targets this entire class. |
| 3 | **`fine-pitch`** (blocked by other nets at tight SMD pads) | **80** | 7.7% | `orangecrab_ext_pll` (45), `glasgow_revC` (25), `haasoscope_pro_max_test` (5), `rp2350_fpga_eensy_prePlane` (5) | Pads with a legal terminal and static path whose pad-to-pad gap is narrower than default `width + 2 * clearance` (600 µm), blocked by other nets' copper: `orangecrab` `U3` (23, e.g. `RAM_D13` `U3-C18` blocked by `RAM_CK+`, `P1.35V`), `U9` (6); `glasgow_revC` `U30` (8, e.g. `/D0` `U30-H7`), `J5` (7); `haasoscope` `U1` (4, `/fpga_ddr/VDD2` `U1-U8`), `U3` (1); `rp2350` `U2` (2), `RN1`/`R7`/`R8` (3). |
| 4 | **`congestion`** (blocked by other nets' copper) | **68** | 6.5% | `fb_t2q_fresh` (18), `fb_t2q_pairs` (18), `fb_t2q_pairs2` (11), `orangecrab_ext_pll` (8), `fb_t2q_human` (7), `rp2350_fpga_eensy_prePlane` (5), `ulx3s` (1) | **54 of 68 (79.4%)** are on the four 2-layer `fb_t2q_*` Allwinner H3–DDR3 bus boards at `U1` (note `fb_t2q_fresh` and `fb_t2q_pairs` are identical files, contributing 18 each), with 1–7 blocking nets (e.g. `fb_t2q_human` `/DDR3 16x1/SDQ11` at `U1-J21` blocked by `/DDR3 16x1/SDQS1N`). Non-`fb_t2q` congestion is only 14 connections across the entire corpus: `orangecrab` `J2` (5, e.g. `IO_MISO` `J2-13` blocked by `P3.3V`), `U6` (2), `U9` (1); `rp2350` `U8` (5, e.g. `/T8F49I2X/PIN.20` `U8-27@1` blocked by `+3V3`/`GND`); `ulx3s` `C71-2` (1, `/serdes/STXP11`). |
| 5 | **`no-blocker`** (legal zero-conflict path not taken) | **29** | 2.8% | `fb_t2q_human` (17), `fb_t2q_pairs2` (10), `fb_t2q_fresh` (1), `fb_t2q_pairs` (1) | **100% on `fb_t2q_*`**, all at `U1` (e.g. `fb_t2q_human` `/DDR3 16x1/SDQM1` at `U1-G20`, `/DDR3 16x1/SDQ1` at `U1-P21`, `/DDR3 16x1/SDQ3` at `U1-U21`). Every `fb_t2q_*` board hit `rip-up repair stopped at its work budget` and ran **0 searches in `cleanup second chance`** — the exact starvation signature seen on `video` (plan item 39 / Step C3). |
| 6 | **`no-terminal` (footprint copper-graphic keepout)** | **3** | 0.3% | `watchy` (2), `esp_prog` (1) | Pad overlapped by a copper graphic inside its own footprint: `esp_prog` `U2-2` (`Net-(C1-Pad1)`, SOT-89 heatsink tab on `F.Cu` — the **only** open connection on `esp_prog`, blocking `46/46`) and `watchy` `AE1-1`/`AE1-2` (meander antenna `F.Cu` copper graphic). |

## Reconciliation notes

- **Zero indeterminate connections across 1,045 opens.** Two `gap_report.py` additions resolved
  cases that the demo classifier previously left `ambiguous` / `indeterminate`:
  1. **Duplicate pad numbers (`@N` suffixes):** KiCad's DSN export renames duplicate pad numbers
     on a footprint (`SW1-2` / `SW1-2@1` on `orangecrab_ext_pll`; `U8-25@1`, `U8-26@1`, `U8-27@1`,
     `U8-33@1` on `rp2350_fpga_eensy_prePlane`). `gap_report.py` now parses DSN component pin
     coordinates to match each physical pad UUID to its unique DSN pin name within 0.05 mm.
  2. **Both-endpoints agreement:** When both endpoints of an isolated DRC open edge carry
     unmatched explanations with the same `(cause, how)` and neither explanation is shared by any
     other edge (e.g. `watchy` `ACC_INT_1` where both `U4-19` and `U6-5` are `no-terminal`),
     `gap_report.py` records `match: "both endpoints"` instead of `ambiguous`.
- **Single router-vs-KiCad count difference (`glasgow_revC`, `/xVBUS`):** KiCad reports 110 open
  connections (`3` on `/xVBUS`) while HyperRoute reports 111 (`4` on `/xVBUS`) because USB-C
  receptacle `J1` has physically overlapping same-net pads (`A4`/`B9` at `(56.695, 93.055)` mm and
  `A9`/`B4` at `(56.695, 97.945)` mm) that KiCad treats as already joined in copper while the DSN
  lists them as separate pins. All 3 KiCad-open `/xVBUS` connections classify cleanly as
  `boxed-in`.
- **`rp2350_fpga_eensy_prePlane` off-board pads:** The board has 33 off-board pads (reported by
  both KiCad and the router with `router_agrees: true`), all contributing **0** off-board
  connections (they are unrouted/mechanical or single-pad ends outside the outline).

## Files in this folder

| file | contents |
|---|---|
| `README.md` | this ledger and K2 priority ranking |
| `summary.json` | per-board and suite totals from `tools/gap_report.py --summary-json` |
| `gaps_krt.json` | full per-connection classification for all 21 KRT boards from `tools/gap_report.py --json` |
