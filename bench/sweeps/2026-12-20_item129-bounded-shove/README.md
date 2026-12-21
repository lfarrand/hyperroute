# Item 129: Bounded shove 29-board evaluation

This sweep evaluates opt-in `--shove` against default routing on all 29 benchmark boards (8 KiCad `10.0.9` demos and 21 `bench/corpus/krt` boards).
Both arms used the same `clang++-18` Release binary (`-DKR_WERROR=ON`) built from `origin/item-129-bounded-shove` (`f6b8a5bc`) merged with `origin/main` (`5db29eb5`).
Subsequent `origin/main` commits up to `5536ded8` did not change default routing or shove.
All runs used `PC in use` mode with ordinary pages and KiCad `10.0.9` import, zone refill, and `kicad-cli pcb drc`.
These runs make no wall-clock speed claims.

## Kill-gate verdict

- **Verdict:** Not kept as a default routing pass (`Kill` criterion triggered: `0 < 10` net KiCad-clean connections across the 29 boards).
- **Net connections gained:** `+0` (`6,745/7,523` default vs `6,745/7,523` with `--shove`; `0` losses on any board).
- **New KiCad `10.0.9` DRC violations:** `0/29` default and `0/29` with `--shove`.
- **Session equality:** All 29 `.ses` outputs matched default byte for byte (`29/29` identical).
- **Shove work:** `70` attempts, `0` verified recoveries, `70` rollbacks, and `56,074` shove expansions (`48` attempts on `interf_u` and `22` attempts on `StickHub`).
- **Option state:** `--shove` stays off by default. Default routing is unchanged, and no PC timing record in `bench/history/pc/` was modified.

## Summary by suite

| Suite | Boards | Default routed | Shove routed | Net delta | New DRC (def / shove) | Shove attempts | Verified recoveries | Rollbacks | Shove expansions | Changed `.ses` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| KiCad demos | 8 | 2,805/2,835 | 2,805/2,835 | +0 | 0 / 0 | 70 | 0 | 70 | 56,074 | 0/8 |
| KRT corpus | 21 | 3,940/4,688 | 3,940/4,688 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | 0/21 |
| **Total** | **29** | **6,745/7,523** | **6,745/7,523** | **+0** | **0 / 0** | **70** | **0** | **70** | **56,074** | **0/29** |

## Per-board results (all 29 boards)

| Suite | Board | Default routed | Shove routed | Delta | New DRC (def / shove) | Attempts | Recoveries | Rollbacks | Shove expansions | `.ses` differs |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| demos | `ecc83-pp` | 20/20 | 20/20 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| demos | `interf_u` | 198/200 | 198/200 | +0 | 0 / 0 | 48 | 0 | 48 | 18,627 | no |
| demos | `pic_programmer` | 125/125 | 125/125 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| demos | `StickHub` | 222/226 | 222/226 | +0 | 0 / 0 | 22 | 0 | 22 | 37,447 | no |
| demos | `multichannel_mixer-unrouted` | 160/160 | 160/160 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| demos | `complex_hierarchy` | 112/112 | 112/112 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| demos | `video` | 1434/1458 | 1434/1458 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `cap_chain` | 4/4 | 4/4 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `esp_prog` | 45/46 | 45/46 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_fresh` | 115/139 | 115/139 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_human` | 118/139 | 118/139 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_pairs` | 115/139 | 115/139 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `fb_t2q_pairs2` | 118/139 | 118/139 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `flat_hierarchy` | 127/127 | 127/127 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `glasgow_revC` | 745/811 | 745/811 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `haasoscope_pro_max_test` | 336/544 | 336/544 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `lvds_converter_dualclk` | 54/54 | 54/54 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `orangecrab_ext_pll` | 548/735 | 548/735 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_csi_underpad_diff` | 4/4 | 4/4 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_diffpair_escape` | 1/1 | 1/1 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_interior_pads` | 3/3 | 3/3 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `qfn_underpad_coupling` | 0/0 | 0/0 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `rp2350_fpga_eensy_prePlane` | 181/227 | 181/227 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `sonde_u` | 66/66 | 66/66 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `splitflap_driver` | 201/201 | 201/201 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `tigard` | 290/290 | 290/290 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `ulx3s` | 691/827 | 691/827 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |
| krt | `watchy` | 178/192 | 178/192 | +0 | 0 / 0 | 0 | 0 | 0 | 0 | no |

## Why `--shove` closed zero connections on these 29 boards

1. On `interf_u` (`198/200`, 2 open) and `StickHub` (`222/226`, 4 open), the pass had repair budget left and tried `48` and `22` bounded 1-to-2 blocker displacements. Every candidate failed exact clearance or pad-connectivity certification and rolled back cleanly.
2. On `esp_prog` (`45/46`, 1 open), the sole open pad (`U2-2`) sits inside a footprint copper-graphic keepout with no legal terminal (recorded in item 127), so no shove candidate existed.
3. On `video` (`1,434/1,458`) and the remaining 10 incomplete KRT boards (`fb_t2q_*`, `glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll`, `rp2350_fpga_eensy_prePlane`, `ulx3s`, `watchy`), the shared repair expansion allowance was already exhausted before `shove_pass()` started, so the pass spent `0` expansions.

Per `AGENTS.md`, this result does not rule out bounded shove on larger boards. Bounded shove targets larger designs with sparse single-open corridors where repair budget remains or where a dedicated shove budget is tested. Re-evaluate `--shove` on a large-board corpus (item 132) or with a separate shove allowance before revisiting.

## Thread determinism (`1t` vs `4t`)

No board changed its `.ses` output under `--shove`. To confirm live multi-thread determinism where `shove_pass()` executed attempts, `interf_u` and `StickHub` were routed with `--threads 1,4 -- --shove`:

| Board | Threads | Routed (KiCad) | New DRC | Shove stats (`att/rec/rb/exp`) | `.ses` SHA-256 | Match |
| --- | ---: | ---: | ---: | --- | --- | --- |
| `interf_u` | 1 | 198/200 | 0 | 48/0/48/18627 | `acfec6d2b7447ee7...` | yes |
| `interf_u` | 4 | 198/200 | 0 | 48/0/48/18627 | `acfec6d2b7447ee7...` | yes |
| `StickHub` | 1 | 222/226 | 0 | 22/0/22/37447 | `f8c04f4f5d41801b...` | yes |
| `StickHub` | 4 | 222/226 | 0 | 22/0/22/37447 | `f8c04f4f5d41801b...` | yes |

Machine-readable data for all 29 boards and full SHA-256 digests are in [results.json](results.json).
