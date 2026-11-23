# Per-pad clearance qualification on the 29 benchmark boards

KiCad 10.0.8 found **40 positive per-pad overrides on five KRT boards**. The other 16 KRT boards and all eight demos have none. The inventory records every positive pad’s UUID, position, net, number and floor. It also records the input board and project hashes, Windows routing counts, A* expansions, native DRC counts and saved DSN and SES fingerprints for every board. [Machine-readable inventory](inventory.json)

The Windows control is HyperRoute `95574227d20cfbbda0810b9f8bbf12538c22bdce`, Clang 23.1.6 with `-ffp-contract=off`, on the Ryzen 9 9950X3D2 with 32 logical CPUs. It requested 32 threads and large pages and stripped pours. All 29 boards finished. The raw results are `D:\hr-krt-9557422-2026-11-23\demo-complete.json` and `run.json`; the completed demo file includes the four boards retried after a Windows process startup stall. The saved sessions and native reports are in `demos\` and `boards\` beside them. The 21 KRT rows agree with the filed Windows record, and the eight demo rows agree with PC record 0006 on routed counts, expansions and new violations. [KRT Windows record](https://github.com/lfarrand/hyperroute/blob/9045b26ad5e60a448d626f3a8becc5dd782389c6/bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json) · [PC demo record 0006](../../history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json)

## The five positive-override boards

Both routed columns give connections joined over total connections, first as KiCad counts them, then as the router reports them. The native DRC columns give violations on the stripped board, on the routed board, and new after subtracting stripped violations by item identity with multiplicity. All measurements in the tables are from the Windows control.

| Board | Positive floors (count × µm) | KiCad | Router | Expansions | Stripped DRC | Routed DRC | New DRC |
|---|---|---:|---:|---:|---:|---:|---:|
| esp_prog | 13 × 50.8, 2 × 1016 | 46/46 | 52/52 | 1,011,145 | 1 | 7 | 6 |
| glasgow_revC | 1 × 250, 6 × 375 | 44/811 | 163/946 | 1,348,095 | 74 | 74 | 0 |
| orangecrab_ext_pll | 6 × 375 | 494/735 | 518/760 | 256,191,093 | 205 | 205 | 0 |
| ulx3s | 2 × 400, 2 × 700 | 609/827 | 645/867 | 517,951,907 | 283 | 303 | 20 |
| watchy | 8 × 100 | 159/192 | 167/200 | 12,496,711 | 219 | 225 | 6 |

## The 24 boards expected to match the saved session

| Suite | Board | KiCad | Router | Expansions | Stripped DRC | Routed DRC | New DRC |
|---|---|---:|---:|---:|---:|---:|---:|
| demos | ecc83-pp | 20/20 | 20/20 | 51,968 | 0 | 0 | 0 |
| demos | interf_u | 198/200 | 198/200 | 57,178,706 | 0 | 0 | 0 |
| demos | pic_programmer | 125/125 | 125/125 | 5,311,093 | 0 | 0 | 0 |
| demos | StickHub | 224/226 | 231/233 | 6,632,984 | 0 | 0 | 0 |
| demos | multichannel_mixer-unrouted | 160/160 | 160/160 | 4,414,300 | 0 | 0 | 0 |
| demos | complex_hierarchy | 112/112 | 112/112 | 1,020,459 | 1 | 1 | 0 |
| demos | kit-dev-coldfire-xilinx_5213 | 517/534 | 526/543 | 192,475,837 | 0 | 0 | 0 |
| demos | video | 1347/1458 | 1360/1471 | 715,031,871 | 0 | 0 | 0 |
| krt-boards | cap_chain | 4/4 | 4/4 | 3,252 | 0 | 0 | 0 |
| krt-boards | fb_t2q_fresh | 111/139 | 111/139 | 122,138,940 | 0 | 0 | 0 |
| krt-boards | fb_t2q_human | 115/139 | 115/139 | 121,745,950 | 0 | 0 | 0 |
| krt-boards | fb_t2q_pairs | 111/139 | 111/139 | 122,138,940 | 0 | 0 | 0 |
| krt-boards | fb_t2q_pairs2 | 111/139 | 111/139 | 148,724,984 | 0 | 0 | 0 |
| krt-boards | flat_hierarchy | 127/127 | 127/127 | 5,959,492 | 2 | 2 | 0 |
| krt-boards | haasoscope_pro_max_test | 256/544 | 256/544 | 242,664,496 | 0 | 0 | 0 |
| krt-boards | lvds_converter_dualclk | 54/54 | 54/54 | 1,853,340 | 0 | 0 | 0 |
| krt-boards | qfn_csi_underpad_diff | 4/4 | 4/4 | 1,534,125 | 0 | 0 | 0 |
| krt-boards | qfn_diffpair_escape | 1/1 | 1/1 | 4 | 0 | 0 | 0 |
| krt-boards | qfn_interior_pads | 3/3 | 3/3 | 38 | 0 | 0 | 0 |
| krt-boards | qfn_underpad_coupling | 0/0 | 0/0 | 0 | 0 | 0 | 0 |
| krt-boards | rp2350_fpga_eensy_prePlane | 139/227 | 180/271 | 65,746,803 | 104 | 104 | 0 |
| krt-boards | sonde_u | 66/66 | 66/66 | 1,036,537 | 35 | 35 | 0 |
| krt-boards | splitflap_driver | 201/201 | 201/201 | 18,998,709 | 5 | 5 | 0 |
| krt-boards | tigard | 261/290 | 303/332 | 45,609,269 | 48 | 48 | 0 |

## Matched qualification

1. At the coordinator’s PC slot, run **all eight demos and all 21 KRT boards**, sequentially, using the pinned candidate’s own KiCad bridge and executable. Save the commit and tree, executable SHA-256, KiCad and compiler versions, command line, source and project hashes, raw results, DSNs, sessions and native DRC reports. The Windows baseline used `--large-pages --threads 32`, stripped pours and a 1200-second external cap. A capped or incomplete result cannot establish equivalence. If main has changed routing since `9557422`, measure it with the same inputs/options before attributing a difference to #100. Publish the two required PC benchmark records after integration in the project’s normal order.
2. On **esp_prog** the two 1.016 mm front fiducials share `Ref*`, `Fid1` and an empty net. The control had two new clearances on UUID `a66154ca-f352-4c46-85cc-f8f40e022877`, zero on `2d155a1a-f657-42da-b8d5-213c35dcb349`. Require zero on both and preserve 46/46 KiCad connections. On **ulx3s**, require the four copper and two hole violations on BAT1 `21cf6b4c-e743-45c8-845d-22fe3575b9e2` to disappear; inspect the other BAT1 pad and both AUDIO1 NPTH holes too. Compare connectivity to 609/827 KiCad and 645/867 router. Inspect residual DRC against the footprint-graphic witnesses. A reduction obtained by dropping connections needs investigation.
3. On **glasgow_revC** and **orangecrab_ext_pll**, require zero new native violations and compare both routed floors and expansions with their rows above. The stripped controls have 74 and 205 pre-existing native violations. On **watchy**, check all eight 100 µm pad floors and compare the six existing new violations by location and net, allowing for KiCad’s regenerated track/via UUIDs. Report any newly introduced violation even if the total falls. For **all five** report absolute before/after counts and their deltas, expansions, DRC types and pad UUIDs. A changed expansion count alone is not a timing result.
4. For **each of the other 24** compare the candidate SES byte for byte by SHA-256 with the saved Windows session. Require unchanged KiCad and router counts, expansion count and native DRC. Preserve the output basenames because they occur in the SES header. Inspect every discrepancy, including a metrics match with a changed session. When evaluating #100 together with #98, keep the original Windows comparison and use #98 alone as the additional control for any difference attributed to pad floors.
5. Run `compare.py` on the two **raw** completed candidate result files on the PC where their report paths resolve. It rejects missing/duplicate boards, subtracts the native DRC reports, identifies new violations touching positive-pad UUIDs, and records the candidate SES hashes and per-board deltas. It checks the exported DSN body against this inventory. Keep the result with the build receipt. Native DRC identity/location review and normal release gates still apply.

```powershell
python bench/sweeps/2026-11-23_per-pad-clearance-qualification/compare.py --demos D:/hr-pr100-candidate/demo-complete.json --krt D:/hr-pr100-candidate/krt.json --output D:/hr-pr100-candidate/compared.json
```

## Evidence available before the PC slot

A read-only native export at `8eb85e77bea8d00c4eeea798486ce972e0159a0c` reproduced the Windows DSN body on **24/24** no-override boards. On the other five, removing only the 40 UUID-specific parser constants restored the control body exactly. DSN body comparisons omit the design path on the first line and normalize line endings. SES hashes cover every original byte. All 29 saved baseline SES hashes matched the earlier recorded fingerprints. The eight independent demo SES files at `8873c92` also matched `9557422` byte for byte. The comparator was exercised on the archived controls. It found all 24 expected sessions and reproduced the two esp_prog and six BAT1 native hits. In scratch copies it detected a one-byte SES change with identical metrics and a one-expansion change with an identical SES. It rejected capped runs and missing or duplicate rows. The 24 candidate-session comparisons await new routed sessions.

The earlier `18a7769` ulx3s dispatch was cancelled in the queue. `fb38548` changed one test and `99b306c` changed CI selection. The later `65a7d82` altered the reader’s native clearance range. `8eb85e7` added the esp_prog witnesses and retained the same production sources as `65a7d82`. The two-board workflow pins main `5e8046b`, #100 `8eb85e7` and the initial #98 integration `c8a5a89`. The separate integration workflow pins #98’s repaired alias implementation `5d0fa82`. Their boards are **esp_prog and ulx3s**. The five-board and 24-board comparisons above remain PC qualification work. [Revision ledger](https://github.com/lfarrand/hyperroute/blob/b3b8946e38a8d5e604a5113538326a3d34a1d05f/bench/sweeps/2026-11-23_pr100-matched-pad-clearance/README.md) · [Two-board comparison](https://github.com/lfarrand/hyperroute/actions/runs/45241374105) · [Repaired integration](https://github.com/lfarrand/hyperroute/actions/runs/45242083096)
