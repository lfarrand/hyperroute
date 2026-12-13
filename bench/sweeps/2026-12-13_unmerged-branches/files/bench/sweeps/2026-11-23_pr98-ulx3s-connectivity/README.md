# ulx3s native connectivity after explicit-pad binding

On the same KiCad 10.0.8 DSN, the #98 reader at `5d0fa82` lost five native connections and gained one. The four-connection difference reproduces in two additional native imports for each side. Combining #98 and #100 gives the same per-net gap counts. [Archived main](https://github.com/lfarrand/hyperroute/actions/runs/45246251063/artifacts/14855704247), [standalone #98](https://github.com/lfarrand/hyperroute/actions/runs/45246251063/artifacts/14857109865), [combined](https://github.com/lfarrand/hyperroute/actions/runs/45246251063/artifacts/14857865958).

| Native net | Main gaps | #98 gaps | #98 + #100 gaps | Terminal named by the incomplete route |
|---|---:|---:|---:|---|
| /flash/FLASH_MOSI | 0 | 1 | 1 | U1-W2 |
| /usb/ANT_433MHz | 0 | 1 | 1 | AE1-1 |
| FTDI_TXD | 0 | 1 | 1 | U6-17 |
| USB_FTDI_D- | 0 | 1 | 1 | U6-9 |
| WIFI_GPIO26 | 0 | 1 | 1 | U9-11 |
| FTDI_nDTR | 1 | 0 | 0 | U6-18 on main |

KiCad scored 609/827 on main and 605/827 with #98. The router scored 645/867 and 609/831. All six nets have identical ordered physical pad lists before and after #98. Elsewhere, 14 nets lost 36 extra memberships, including 19 on GND. Four removed entries had been counted as *missing* in the router report, one on each of BTN_R, BTN_U, SD_D0 and SD_D3. This explains why the router still reports 222 missing connections while native KiCad gaps rise from 218 to 222. The five new gaps all have the router reason “no room left by other nets' routing”. Neither side dropped a net in the final verifier.

Main, #98, and #98 + #100 recorded 20, 17, and 14 new native DRC violations respectively in the original imports. Counts alone cannot establish that the same physical violations persist. The saved native control and repeat imports are in the linked artifacts. The adjacent JSON records the per-net occurrence counts, ordered pad identities for the six changing nets, source trees and hashes.

Negotiation pass 1 used 7,474,222 fewer expansions with #98. Passes 2–17 had matching expansion and search counts. The victims selected when settling routing conflicts depend on connection counts, so the changed counts on the other 14 nets are a testable mechanism. Equal search counters cannot establish equal geometry or victim order.

The [bounded hosted experiment](https://github.com/lfarrand/hyperroute/actions/runs/45255958946) checks main and #98 against the archived DSN/session hashes before comparing two interventions. The first gives the corrected reader the measured main connection counts **only when ranking endgame victims**. It is a diagnostic counterfactual. The second keeps the corrected counts everywhere and breaks an exact connection-count and conflict-count tie by removing the route with fewer grid steps. Both keep #98's exact physical pad membership and native scoring. Phase snapshots record per-net routing, unique edge count and a stable undirected grid-edge digest; the victim trace records order, priority and conflicts.

A production candidate would need to recover at least 609/827 with the corrected router denominator of 831; examine individual recovered and newly lost nets, native DRC identities and physical contacts as well as the total, then repeat on the integrated sources and both suites. Neither experimental ordering is part of PR #98. No PC routing or timing was used.

## Controlled endgame result

The [four-arm run](https://github.com/lfarrand/hyperroute/actions/runs/45255958946/artifacts/14865156994) reproduced both archived controls. The ZIP digest, binary and session hashes, per-net results, DRC categories and per-phase edge-set differences are recorded in [ordering.json](ordering.json).

| Arm | KiCad physical | Router | Expansions | New native DRC |
|---|---:|---:|---:|---:|
| Main | 609/827 | 645/867 | 517,951,907 | 20 |
| Corrected reader | 605/827 | 609/831 | 502,798,015 | 17 |
| Corrected reader with old victim ranks | 609/827 | 613/831 | 510,411,709 | 20 |
| Corrected reader with installed-step tie-break | 609/827 | 613/831 | 510,411,709 | 20 |

All four arms had matching per-net grid-edge counts and hashes after each of the 17 negotiation passes. Correcting membership reduced BTN_L’s victim rank from 3 to 2, tying SD_D1’s 2. Both had one conflict. The corrected reader selected BTN_L at zero-based victim index 25, where main had selected SD_D1. Main did not evict BTN_L. After settlement the per-net edge sets differed on BTN_L, SD_D1 and +3V3. The divergence reached four of the final six connectivity witnesses during the first repair pass and the remaining two in the last chance pass.

Restoring main’s ranks only in the victim comparison reproduced main’s entire eviction sequence and exact SES, including all five lost connections and the former gap on FTDI_nDTR. This isolates the ranking change as sufficient to explain the ulx3s connectivity difference on this input. The installed-step tie-break also restored every per-net gap and the exact SES with corrected memberships. It exchanged two earlier victims at indices 12–13, with identical phase-boundary geometry. Both interventions used 7,540,198 fewer expansions than main.

The three imports of the same session each reported 20 added violations. KiCad assigned 7 clearances and 2 shorts to the main and old-rank imports, and 8 clearances and 1 short to the installed-step import. These counts establish agreement with the aggregate main limit and variability in the witness classification for identical copper. The straight reader scored 17. Physical witness comparison is part of the hosted screen. Neither the lower standalone count nor the identical SES provides evidence that #100’s different copper has the same DRC profile.

### Required CI and next screen

[Required head CI](https://github.com/lfarrand/hyperroute/actions/runs/45240148495/job/137922274652) passed seven of eight jobs. Its two failed assertions are the StickHub router floors, 224/226 against 231, and synthetic StickHub-rules, 197/226 against 204. Each exactly met its native KiCad floor (224 and 197), matched its stored expansion count (6,632,984 and 10,401,143), and added zero DRC. The standard StickHub router floor exceeds the entire corrected denominator. A rerun cannot reconcile that contract. Keep the floors until the matched 29-board PC run and update them only for accepted changes with the benchmark record.

[The screening-only candidate](https://github.com/lfarrand/hyperroute/commit/823bb9b9cb2d9576b0e9226e4ed28a73bccdd075) implements the final tie-break without importing old ranks or adding a board-specific exception. [Hosted cross-board screen](https://github.com/lfarrand/hyperroute/actions/runs/45281565869) compares main, the standalone reader and that commit on eight demos, synthetic StickHub-rules, ulx3s, RP2350, Glasgow and esp_prog. Native connectivity, per-net gaps, DRC witnesses and expansions decide whether the tie-break warrants broader qualification. Timing and the PC records remain separate.

## Cross-board screen result and decision

[Run 45281565869](https://github.com/lfarrand/hyperroute/actions/runs/45281565869) completed both jobs (`ubuntu-24.04`, KiCad `10.0.8`): [demos artifact 14869689565](https://github.com/lfarrand/hyperroute/actions/runs/45281565869/artifacts/14869689565) (`sha256:fc1f5bf9d9e00a4747f247697ef868dd5eb01037cbd83d62bf3355d4de9971fb`) and [controls artifact 14870963377](https://github.com/lfarrand/hyperroute/actions/runs/45281565869/artifacts/14870963377) (`sha256:3e9be52a10f839a7ed36b7e40cbdb880c0d3fe05b92f7b208cf7d92e9e3244ef`). All six `compile_commands.json` copies are byte-identical (`sha256:e00a91c549a8...`, 23 translation units, `-O3 -DNDEBUG -std=c++20 -ffp-contract=off -Werror`). Each arm built one matching binary across both suites (`main` `d9d0042`, `reader` `5d0fa82`, `candidate` `823bb9b`). Between `d9d0042` and `5d0fa82` the only C++ source difference is `src/dsn_reader.cpp`; between `5d0fa82` and `823bb9b` the only file difference is `src/router_endgame.cpp`. Every board shared identical `source_sha`, `dsn_sha` and router arguments across the three arms, and `ulx3s` reproduced run `45255958946` (`ordering.json`) on every hash, count and DRC total. Full per-board data, hashes, gap deltas and witness checks are recorded in [cross-board-screen.json](cross-board-screen.json).

| Board | Main (`d9d0042`) router / native / exp / DRC | `#98` reader (`5d0fa82`) router / native / exp / DRC | Candidate (`823bb9b`) router / native / exp / DRC | SES identity |
|---|---:|---:|---:|---|
| ecc83-pp | 20/20 · 20/20 · 51,968 · 0 | 20/20 · 20/20 · 51,968 · 0 | 20/20 · 20/20 · 51,968 · 0 | all identical |
| complex_hierarchy | 112/112 · 112/112 · 1,020,459 · 0 | 112/112 · 112/112 · 1,020,459 · 0 | 112/112 · 112/112 · 1,020,459 · 0 | all identical |
| pic_programmer | 125/125 · 125/125 · 5,311,093 · 0 | 125/125 · 125/125 · 5,311,093 · 0 | 125/125 · 125/125 · 5,311,093 · 0 | all identical |
| StickHub | 231/233 · 224/226 · 6,632,984 · 0 | 224/226 · 224/226 · 6,632,984 · 0 | 224/226 · 224/226 · 6,632,984 · 0 | all identical |
| StickHub-rules | 204/233 · 197/226 · 10,401,143 · 0 | 197/226 · 197/226 · 10,401,143 · 0 | 197/226 · 197/226 · 10,401,143 · 0 | all identical |
| interf_u | 198/200 · 198/200 · 57,178,706 · 0 | 198/200 · 198/200 · 57,178,706 · 0 | **197/200 · 197/200** · 53,072,477 · 0 | reader = main; candidate differs |
| multichannel_mixer-unrouted | 160/160 · 160/160 (40 off) · 4,414,300 · 0 | 160/160 · 160/160 (40 off) · 4,414,300 · 0 | 160/160 · 160/160 (40 off) · 4,414,300 · 0 | all identical |
| kit-dev-coldfire-xilinx_5213 | 526/543 · 517/534 · 192,475,837 · 0 | 517/534 · 517/534 · 192,475,837 · 0 | 519/534 · 519/534 · 190,297,630 · 0 | reader = main; candidate differs |
| video | 1360/1471 · 1347/1458 · 715,031,871 · 0 | 1347/1458 · 1347/1458 · 715,031,871 · 0 | 1355/1458 · 1355/1458 · 712,985,441 · 0 | reader = main; candidate differs |
| esp_prog (`--large-pages`) | 52/52 · 46/46 · 1,011,145 · 6 | 46/46 · 46/46 · 1,011,145 · 6 | 46/46 · 46/46 · 1,011,145 · 6 | all identical |
| glasgow_revC (`--large-pages`) | 163/946 · 44/811 · 1,348,095 · 0 | 102/879 · 44/811 · 1,348,095 · 0 | 102/879 · 44/811 · 1,348,095 · 0 | all identical |
| rp2350_fpga_eensy_prePlane (`--large-pages`) | 180/271 · 139/227 · 65,746,803 · 0 | 154/241 · 140/227 · **102,799,821** · 0 | 154/241 · 140/227 · **102,819,345** · 0 | candidate = reader; both differ from main |
| ulx3s (`--large-pages`) | 645/867 · 609/827 · 517,951,907 · 20 | 609/831 · 605/827 · 502,798,015 · 17 | 613/831 · 609/827 · 510,411,709 · 20 | candidate = main; reader differs |

### Key findings

- **Disqualifying regression on required CI board `interf_u`**: `candidate` (`823bb9b`) drops both native KiCad and router routed counts from `198/200` to `197/200` (`-1`; recovers `/DONE`, newly loses `/MA15` and `/PC-WR`, expansions `-7.18%`, `0` DRC). That fails both `BASELINES` (required `kicad-roundtrip`) and `FULL_BASELINES` (`full-gate`) on protected native connectivity. Standalone `#98` reader (`5d0fa82`) matches `main` byte-for-byte on `interf_u`.
- **Both StickHub CI floor issues are stale denominator floors, not routing regressions**: `main`, `reader` and `candidate` produce byte-identical SES (`d089c233bb71` on `StickHub`, `fe1081ae3800` on `StickHub-rules`), identical expansions (`6,632,984` and `10,401,143`), identical native counts (`224/226` and `197/226`) and `0` DRC. Removing seven duplicate `@`-pin memberships lowers the router denominator from `233` to `226`, moving router-reported counts from `231/233` to `224/226` (`StickHub`, where the stored floor `231` exceeds the entire corrected denominator `226`) and from `204/233` to `197/226` (`StickHub-rules`). The same denominator reconciliation explains `full-gate` (`45234387209`) on `kit-dev-coldfire-xilinx_5213` (`526/543 -> 517/534`, byte-identical SES) and `video` (`1360/1471 -> 1347/1458`, byte-identical SES), where router counts now match KiCad's native counts (`517/534` and `1347/1458`).
- **`coldfire` and `video` under `candidate`**: `candidate` nets `+2` native on `coldfire` (`517 -> 519/534`, `-1.13%` expansions, `0` DRC, 15-net churn: recovers 9 gaps across 8 nets, newly loses 7 nets) and `+8` native on `video` (`1347 -> 1355/1458`, `-0.29%` expansions, `0` DRC, 15-net churn: recovers 12 gaps across 11 nets, newly loses 4 gaps across 4 nets). Neither offsets the protected `interf_u` loss.
- **`rp2350_fpga_eensy_prePlane` work increase**: Standalone `#98` reader (`5d0fa82`) changes SES (`7bdf49f81b19 -> 383eaf5c31d8`), gains `+1` native (`139 -> 140/227`, recovering 4 gaps on `/T8F49I2X/PIN.11` and `/T8F49I2X/PIN.6` while losing 3 gaps on `/T8F49I2X/PIN.10`, `/T8F49I2X/PIN.19` and `Net-(U2-GPIOR_35_CSO)`), keeps `0` DRC, and raises expansions by `+56.36%` (`65,746,803 -> 102,799,821`, `+37,053,018`). `candidate` (`823bb9b`) produces the exact same `reader` SES (`383eaf5c31d8`) and native count (`140/227`) while adding another `+19,524` expansions (`102,819,345`, `+56.39%` vs `main`).
- **`glasgow_revC`**: All three arms produce byte-identical SES (`6abf94e1d84f`), `44/811` native, `1,348,095` expansions and `0` DRC. The `#98` reader drops router counts from `163/946` to `102/879` (`-61/-67`), leaving the remaining 68-connection denominator gap for Glasgow's own work.
- **`esp_prog` and `ulx3s` DRC witness verification**: On `esp_prog`, all three arms share the exact same SES (`a5fae0c20300`), `46/46` native, `1,011,145` expansions and `6` added DRC (`5` clearance, `1` shorting_items) on the exact same six physical item pairs (`reader` and `candidate` drop router count from `52/52` to `46/46`); KiCad 10.0.8 swapped the `clearance`/`shorting_items` label between the `U2` polygon–track and `U2` polygon–via pairs in `candidate`. On `ulx3s`, `candidate` matched `main`'s exact SES (`712fbc3dc452`), `609/827` native, `613/831` router, `20` DRC (`8` clearance, `2` hole_clearance, `1` shorting_items, `9` solder_mask_bridge) and `-1.46%` expansions (`510,411,709`); KiCad 10.0.8 selected different adjacent segments on `RP2`/`RP3` for four `solder_mask_bridge` reports on that identical copper. Standalone `reader`'s `17` DRC (`-3` vs `main`) is the direct consequence of leaving `/usb/ANT_433MHz` unrouted (removing its 3 `BAT1` pad-1 violations).

### Decision

- **Do not promote `823bb9b`** (`evidence/pr98-copper-tie-candidate`) into PR #98 (`t3/krt-offboard-pad-binding` at `5d0fa82`). A change that breaks the protected `interf_u` native connectivity floor (`198 -> 197`) and adds expansions on `rp2350` is not justified by recovering `ulx3s`.
- **Retain history and hold baselines**: Keep `t3/krt-offboard-pad-binding` at `5d0fa82`, keep `evidence/pr98-copper-tie-candidate` (`823bb9b`) and this evidence branch intact, and make no edits to `BASELINES` or `FULL_BASELINES` now.
- **Staging**: PR #98 remains held pending disposition of standalone `5d0fa82`'s `ulx3s` (`-4` native) and `rp2350` (`+56.36%` expansions) deltas and coverage of the remaining 17 KRT boards (or integrated checks with `#100`/`#103`/`#104` via hosted functional runs if needed). Any 29-board PC qualification, timing, benchmark record and synchronized router-floor reconciliation (`StickHub` 224, `StickHub-rules` 197, `coldfire` 517, `video` 1347) stays staged behind PR #90. No PC build, route, DRC or timing was run.

