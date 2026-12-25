# Item 229: Obstacle classes behind bare-board proofs

**Date:** 2026-12-25
**Plan item:** 229
**Base commit:** `8df7a18c`
**Environment:** WSL2 Ubuntu 24.04 x86_64 on AMD Ryzen 9 9950X3D2, `g++-13` (13.3.0) Release (`-O3 -DKR_WERROR=ON`), KiCad `10.0.9`, ordinary pages (no `--large-pages`), slot `PC in use` (functional and count check only, zero wall-clock speed claims).
**Baselines:** `bench/history/pc/0037_2026-12-23_pr-327-phase-memory-and-attempts-on-demos_92830d5.json` (8 demos), `bench/history/krt-boards/0031_2026-12-24_item-384-permitted-keepouts-on-krt-boards_ec92aa9.json` (21 KRT boards), and `bench/sweeps/2026-12-22_item227-designer-copper/ledger.csv` (item 227 designer copper).

## Summary

- **Boards checked:** 29 (8 KiCad `10.0.9` demos and 21 `bench/corpus/krt` boards) routed with `--explain-unrouted`.
- **Route identity:** 29/29 boards match the default baselines in routed count (`6,729/7,523`, `2,805/2,835` demos and `3,924/4,688` KRT), new KiCad `10.0.9` DRC violations (`0`), vias, track length and pre-explain routing expansions.
- **Explanation coverage:** `794/794` open connections get a `scoped_core` record (`0` missing, `0` wording violations):
  - `474` bounded-window UNSAT cores (`window_unsat_core`);
  - `261` obstacle-only bare-board proofs (`bare_board_no_path`);
  - `59` stated no-core reasons (`36` `no_terminal_pad_access`, `20` `no_contending_blockers`, `2` `sat_solution_not_committed`, `1` `window_cell_limit_exceeded`).
- **Bare-board obstacle attribution:** `261/261` bare-board proofs name an inclusion-minimal set of blocking static objects (`0` missing).
  - `same_part_pad` appears in `250` proofs (`347` pad objects).
  - `other_part_pad` appears in `18` proofs (`20` objects: `19` SMD pads and `1` `fixed_copper`).
  - `243` proofs name `same_part_pad` alone, `11` name `other_part_pad` alone, and `7` name both.
  - `keepout`, `hole`, `board_edge`, `via_rule` and `layer_limit` each have a count of `0` on the 29 boards.
  - `220` proofs name `1` object, `26` name `2` objects, and `15` name `3` to `10` objects (deep interior BGA balls on Haasoscope, OrangeCrab and Glasgow).

## Counts by obstacle class and by board

A proof can name objects from more than one class, so a row sum can exceed its proof count. All 24 other boards (`8` KiCad demos and `16` KRT boards) have `0` bare-board proofs.

| Board | Routed (KiCad) | Open | New DRC | Bare-board proofs | `same_part_pad` | `other_part_pad` | `keepout` | `hole` | `board_edge` | `via_rule` | `layer_limit` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `glasgow_revC` | 739/811 | 72 | 0 | 49 | 47 | 4 | 0 | 0 | 0 | 0 | 0 |
| `haasoscope_pro_max_test` | 336/544 | 208 | 0 | 97 | 97 | 0 | 0 | 0 | 0 | 0 | 0 |
| `orangecrab_ext_pll` | 542/735 | 193 | 0 | 102 | 101 | 6 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 179/227 | 48 | 0 | 7 | 0 | 7 | 0 | 0 | 0 | 0 | 0 |
| `ulx3s` | 689/827 | 138 | 0 | 6 | 5 | 1 | 0 | 0 | 0 | 0 | 0 |
| All 24 other boards (8 demos, 16 KRT) | 4,244/4,379 | 135 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| **Total (29 boards)** | **6,729/7,523** | **794** | **0** | **261** | **250** | **18** | **0** | **0** | **0** | **0** | **0** |

## Comparison with item 227 designer copper

`tools/gap_report.py` matches all `261/261` bare-board proofs (`0` unmatched) to rows in `bench/sweeps/2026-12-22_item227-designer-copper/ledger.csv`.

- `168` proofs have a designer path in item 227. `93` proofs have no designer path (`92` on Haasoscope and `1` on RP2350, where the public designer layouts are incomplete or have different nets).
- Among the `168` proofs with a designer path, `151` (`89.9%`) break the default rules that the router received: they use a narrower track (`109`), a smaller via (`123`) or a smaller clearance (`140` `rule` violations, `142` `margin` violations).
- On `rp2350_fpga_eensy_prePlane`, all `7` proofs are `other_part_pad`: decoupling capacitors (`C16-1`, `C22-1`, `C23-1`, `C26-1`) sit near or opposite the fine-pitch BGA and QFN pads and block the default 600 µm via and 200 µm clearance.
- Only `3` proofs (`+1V2 TP2-1`, `+1V2 C14-1` and `/IO_Banks/VIO_AUX J5-44` on `glasgow_revC`) have item 227 class `none` with zero clearance violations (`margin=0`, `rule=0`, `copper=0`). On those three connections, conservative grid quantization around `U30-E4` and `C24-1` closed the bare-board search.

| Obstacle class | Proofs | Matched in item 227 | Designer path | No designer path | `off-grid` | `small-via` | `narrow-track` | `partial-via` | `pour` | `free-angle` | `none` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `same_part_pad` | 250 | 250 | 158 | 92 | 136 | 114 | 103 | 4 | 3 | 3 | 7 |
| `other_part_pad` | 18 | 18 | 17 | 1 | 15 | 15 | 12 | 0 | 0 | 0 | 1 |
| `keepout` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `hole` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `board_edge` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `via_rule` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `layer_limit` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

| Board | Bare-board proofs | Designer path | No designer path | Narrow track, small via or rule violation | `off-grid` | `small-via` | `narrow-track` | `rule` viol | `none` and clean |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `glasgow_revC` | 49 | 49 | 0 | 36 | 32 | 31 | 20 | 36 | 3 |
| `haasoscope_pro_max_test` | 97 | 5 | 92 | 5 | 3 | 4 | 5 | 5 | 0 |
| `orangecrab_ext_pll` | 102 | 102 | 0 | 98 | 98 | 77 | 74 | 87 | 0 |
| `rp2350_fpga_eensy_prePlane` | 7 | 6 | 1 | 6 | 6 | 5 | 6 | 6 | 0 |
| `ulx3s` | 6 | 6 | 0 | 6 | 6 | 5 | 6 | 6 | 0 |
| **Total** | **261** | **168** | **93** | **151** | **145** | **122** | **111** | **140** | **3** |

## Model change needed for each obstacle class

| Obstacle class | 29-board proofs | Primary physical cause on these boards | Model change needed |
|---|---:|---|---|
| `same_part_pad` | 250 | Adjacent BGA and fine-pitch SMD pads of the same package block track escape and 600 µm via placement under default 200 µm / 200 µm / 600 µm rules. | Supply the board's real fine-pitch project rules (width, clearance, via size) first; add fine-pitch off-grid / exact-via breakout (items 230, 240) and neck-down clearance support inside dense packages. |
| `other_part_pad` | 18 | Opposite-side decoupling capacitors (`C16`, `C18`, `C19`, `C22`, `C23`, `C24`, `C26`, `C55`, `C59`, `C65`, `C77`) and adjacent parts block through-via landing sites beneath fine-pitch pads. | Same fine-pitch via/clearance rules, exact off-grid via landing search, and blind/buried or offset microvia support when opposite-side pads occupy the through-via site. |
| `keepout` | 0 | None on the 29 benchmark boards (synthetic fixture tested). | No model change needed for the 29-board bare-board proofs; keep exact keepout and graphic-access support. |
| `hole` | 0 | None on the 29 benchmark boards (synthetic fixture tested). | No model change needed for the 29-board bare-board proofs; hole/cutout clearances remain hard fabrication limits. |
| `board_edge` | 0 | None on the 29 benchmark boards (synthetic fixture tested). | No model change needed for the 29-board bare-board proofs; edge-pad windows already handle intentional edge fingers. |
| `via_rule` | 0 | None on the 29 benchmark boards (synthetic fixture tested). | No model change needed for the 29-board bare-board proofs; via-in-pad and partial-via span options already exist when a board allows them. |
| `layer_limit` | 0 | None on the 29 benchmark boards (synthetic fixture tested). | No model change needed for the 29-board bare-board proofs; user net-layer restrictions remain hard constraints. |

## Reproduction

```bash
python3 tools/bench.py --router build/hyperroute --demos --explain-unrouted --out out/demos --json out/demos.json
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --explain-unrouted --out out/krt --json out/krt.json
```

Full per-board counts, `.ses` SHA-256 digests, per-proof obstacle sets and item 227 matches are in `results.json`.
