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
