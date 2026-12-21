# Item 108: 29-board verifier and KiCad 10.0.9 DRC clearance comparison

**Date:** 2026-12-20
**Plan item:** 108
**Base:** `main` at `5db29eb5`
**Environment:** WSL2 Ubuntu 24.04 x86_64, `clang++-18`, KiCad `10.0.9`, ordinary pages, slot `in use` (no timing claims).

## Summary

- **Boards checked:** 29 (8 KiCad 10.0.9 demos and 21 `bench/corpus/krt` boards).
- **Default routing parity:** 29 of 29 boards match `pc/0034` and `krt-boards/0027` in exact expansion counts (2,805 of 2,835 demo connections and 3,940 of 4,688 KRT connections; 0 new KiCad DRC violations).
- **Verifier findings:** 0 final copper `verifier_violations` across all 29 boards.
- **Clearance disagreements:** 0 across all 29 boards (`within tolerance`: 0, `unresolved groups`: 0, `DRC at limit`: `no` on all 29 boards).
- **Pre-existing clearance errors:** 8 KRT boards have 250 baseline clearance errors total (maximum 148 on `orangecrab_ext_pll`, below KiCad limit 199). The comparison subtracts all 250 baseline errors by signature with 0 unresolved groups.
- **Pass semantics:** Both checkers report failures only. A passing board gives no measured gap. Missing distances stay `null`, and historical benchmark records without a comparison keep `unavailable`.
- **Arc discrepancy fixtures (live KiCad 10.0.9):**
  - Round-rectangle pad with 2.0 mm corner arc: `verify_routes()` and `hyperroute --report` measured `144.894 um` to the DSN polygon; live KiCad `10.0.9` DRC measured `150.0 um` to the true arc (`1` `distance` disagreement, `delta_um = 5.106`).
  - Copper `(arc ...)` track: KiCad `10.0.9` DSN export writes a straight chord, so `verify_routes()` reported no violation while live KiCad `10.0.9` DRC measured `150.0 um` (`1` `kicad_only` disagreement, `verifier_um = null`).
  - Synthetic `5 um` arc fixture: emits `1` ledger entry with both measured values and survives `bench_history.py` serialization.

## Per-board comparison

| Suite | Board | Routed | Expansions match baseline | Baseline clearance | Routed clearance | New DRC | Verifier violations | Disagreements | Within tolerance | Unresolved groups | DRC at limit |
| --- | --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| demos | `ecc83-pp` | 20/20 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `interf_u` | 198/200 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `pic_programmer` | 125/125 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `StickHub` | 222/226 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `multichannel_mixer-unrouted` | 160/160 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `complex_hierarchy` | 112/112 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| demos | `video` | 1434/1458 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `cap_chain` | 4/4 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `esp_prog` | 45/46 | yes | 1 | 1 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_fresh` | 115/139 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_human` | 118/139 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_pairs` | 115/139 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_pairs2` | 118/139 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `flat_hierarchy` | 127/127 | yes | 2 | 2 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `glasgow_revC` | 745/811 | yes | 1 | 1 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `haasoscope_pro_max_test` | 336/544 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `lvds_converter_dualclk` | 54/54 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `orangecrab_ext_pll` | 548/735 | yes | 148 | 148 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_csi_underpad_diff` | 4/4 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_diffpair_escape` | 1/1 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_interior_pads` | 3/3 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_underpad_coupling` | 0/0 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `rp2350_fpga_eensy_prePlane` | 181/227 | yes | 49 | 49 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `sonde_u` | 66/66 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `splitflap_driver` | 201/201 | yes | 0 | 0 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `tigard` | 290/290 | yes | 25 | 25 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `ulx3s` | 691/827 | yes | 8 | 8 | 0 | 0 | 0 | 0 | 0 | no |
| krt | `watchy` | 178/192 | yes | 16 | 16 | 0 | 0 | 0 | 0 | 0 | no |

## Reproduction

Run both suites with `tools/bench.py` (default settings, ordinary pages) and inspect `checker_comparison` in each output row:

```bash
python3 tools/bench.py --router build-clang/hyperroute --demos --out out/demos --json out/demos.json
python3 tools/bench.py --router build-clang/hyperroute --boards bench/corpus/krt --out out/krt --json out/krt.json
```

Full per-board counts, `.ses` SHA-256 digests, and `checker_comparison` objects are in `results.json`.
