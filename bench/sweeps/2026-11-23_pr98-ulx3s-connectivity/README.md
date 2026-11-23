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
