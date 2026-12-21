# Item 130: 29-board open-connection explanation audit

**Date:** 2026-12-20
**Plan item:** 130
**Environment:** WSL2 Ubuntu 24.04 x86_64 on AMD Ryzen 9 9950X3D2, `clang++-18` Release (`-DKR_WERROR=ON`), KiCad `10.0.9`, ordinary pages (no `--large-pages`), slot `PC in use` (no wall-clock speed claims).
**Baselines:** `bench/history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json` (8 demos), `bench/history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json` (21 KRT boards), and `.ses` SHA-256 digests in `bench/sweeps/2026-12-19_item94-escape-lanes/results.json`.

## Summary

- **Boards audited:** 29 (8 KiCad `10.0.9` demos and 21 `bench/corpus/krt` boards) routed with `--explain-unrouted` and `--report`.
- **Route identity:** 29/29 `.ses` files match the default baseline byte for byte (SHA-256), and 29/29 routing expansion counts (all phases before `explain`) match the default baseline.
- **Completion and DRC:** KiCad `10.0.9` counted `2805/2835` routed connections on the 8 demos (`30` open) and `3940/4688` on the 21 KRT boards (`748` open), with `0` new DRC violations across all 29 boards.
- **Explanation coverage:** `778/778` open connections across `581` open nets received a structured `scoped_core` record (`0` missing).
  - Bounded-window minimal UNSAT cores (`window_unsat_core`): `460` (`25` demos, `435` KRT).
  - Obstacle-only bare-board proofs (`bare_board_no_path`): `261` (`0` demos, `261` KRT).
  - Stated no-core reasons (`no_core`): `57` (`36` `no_terminal_pad_access`, `17` `no_contending_blockers`, `3` `sat_solution_not_committed`, `1` `window_cell_limit_exceeded`).
- **Strict wording verifier:** C++ `kr::verify_scoped_core_wording` and `kr::verify_explanation_text_wording` ran `2925` checks (`2147` JSON `scoped_core`, `stage`, and `reasons` checks plus `778` `--explain-unrouted` stderr line checks) across all 29 boards with `0` wording violations.

## Edge case found and fixed during the 29-board run

- On the first 29-board pass, the C++ wording verifier found `5` open `GND` pads (`U3-AB7`, `U3-V17`, `U3-Y14`, and `U3-Y16` on `haasoscope_pro_max_test`, and `U4-J2` on `orangecrab_ext_pll`) where negotiation had set `NetState::unreachable` against an intermediate net tree, but the full-board `explain_net` search found a path ignoring other nets' copper (`bare_board_proven == false`).
- Because `pad_reasons()` still emitted the stale `boxed in: no path even ignoring other nets' routing` text in `stage` and `issues`, those `5` pads caused `10` wording violations (`5` in `.route.json` and `5` on stderr).
- `sanitize_unproven_stage_wording()` and `sync_unrouted_issues_from_explain()` in `src/unrouted_explain.cpp` (called from `src/router.cpp`) now replace stale `no path` stage wording whenever `bare_board_proven == false` and rebuild the net's `issues` list from `explain`. `verify_route_result_wording()` also checks per-pad bare-board proof on net-level `issues` lines, and a Catch2 regression test covers this case in `tests/test_unrouted_explain.cpp`.
- Re-running `haasoscope_pro_max_test` and `orangecrab_ext_pll` kept byte-identical `.ses` files, exact routing expansions, and `0` new DRC violations, and reduced wording violations across all 29 boards to `0`.

## Per-board results

| Suite | Board | Routed (KiCad) | Open | New DRC | SES == base | Exp == base | Window cores | Bare-board proofs | No-core reasons | Missing | Wording violations |
| --- | --- | ---: | ---: | ---: | --- | --- | ---: | ---: | ---: | ---: | ---: |
| demos | `ecc83-pp` | 20/20 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| demos | `interf_u` | 198/200 | 2 | 0 | yes | yes | 2 | 0 | 0 | 0 | 0 |
| demos | `pic_programmer` | 125/125 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| demos | `StickHub` | 222/226 | 4 | 0 | yes | yes | 3 | 0 | 1 | 0 | 0 |
| demos | `multichannel_mixer-unrouted` | 160/160 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| demos | `complex_hierarchy` | 112/112 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| demos | `video` | 1434/1458 | 24 | 0 | yes | yes | 20 | 0 | 4 | 0 | 0 |
| krt | `cap_chain` | 4/4 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `esp_prog` | 45/46 | 1 | 0 | yes | yes | 0 | 0 | 1 | 0 | 0 |
| krt | `fb_t2q_fresh` | 115/139 | 24 | 0 | yes | yes | 24 | 0 | 0 | 0 | 0 |
| krt | `fb_t2q_human` | 118/139 | 21 | 0 | yes | yes | 21 | 0 | 0 | 0 | 0 |
| krt | `fb_t2q_pairs` | 115/139 | 24 | 0 | yes | yes | 24 | 0 | 0 | 0 | 0 |
| krt | `fb_t2q_pairs2` | 118/139 | 21 | 0 | yes | yes | 16 | 0 | 5 | 0 | 0 |
| krt | `flat_hierarchy` | 127/127 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `glasgow_revC` | 745/811 | 66 | 0 | yes | yes | 17 | 49 | 0 | 0 | 0 |
| krt | `haasoscope_pro_max_test` | 336/544 | 208 | 0 | yes | yes | 108 | 97 | 3 | 0 | 0 |
| krt | `lvds_converter_dualclk` | 54/54 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `orangecrab_ext_pll` | 548/735 | 187 | 0 | yes | yes | 83 | 102 | 2 | 0 | 0 |
| krt | `qfn_csi_underpad_diff` | 4/4 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `qfn_diffpair_escape` | 1/1 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `qfn_interior_pads` | 3/3 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `qfn_underpad_coupling` | 0/0 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 181/227 | 46 | 0 | yes | yes | 18 | 7 | 21 | 0 | 0 |
| krt | `sonde_u` | 66/66 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `splitflap_driver` | 201/201 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `tigard` | 290/290 | 0 | 0 | yes | yes | 0 | 0 | 0 | 0 | 0 |
| krt | `ulx3s` | 691/827 | 136 | 0 | yes | yes | 124 | 6 | 6 | 0 | 0 |
| krt | `watchy` | 178/192 | 14 | 0 | yes | yes | 0 | 0 | 14 | 0 | 0 |

## Reproduction

Run `tools/bench.py` with `--explain-unrouted` on the 8 KiCad `10.0.9` demos and the 21 `bench/corpus/krt` boards, then verify every emitted `scoped_core`, `stage`, `reasons`, and stderr line with `kr::verify_scoped_core_wording` and `kr::verify_explanation_text_wording`.

```bash
python3 tools/bench.py --router build/hyperroute --demos --out out/demos -- --explain-unrouted
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --out out/krt -- --explain-unrouted
```

Full per-board counts, `.ses` SHA-256 digests, expansion counts, reason breakdowns, and wording check counts are in `results.json`.
