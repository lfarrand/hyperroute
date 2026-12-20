# Residual-phase capture on the Windows PC, 2026-11-24

All 29 boards completed three rotated rounds at `1962cab5c92e4c61e093983d782da4834d1f986d`. The 174 runs used one executable at eight threads with `--large-pages --speculate 0`. Only the trace variant added `--profile-residual`. Every board had the same session digest, routed count, search count and logical expansions across all six runs. Phase work matched across variants. Ordered endgame calls, per-call expansions and clean-up decisions matched across trace rounds. This measurement did not run a speculative endgame or clean-up worker.

The subsequent [step 23 PC comparison](../../sweeps/2026-11-24_item13-late-phases/README.md) measured the implemented late phases at one and eight threads on these same inputs.

## What the measurements support

- **Endgame.** Each round recorded 632 selections and 194 seed launches. Twelve seeded attempts reached the whole-net fallback on seven boards. The upper bound sums the smaller of the seed-to-fallback launch interval and the fallback route time for each pair. On coldfire the median saving available was 155.4 ms (115.1–183.9 ms) and on video 165.1 ms (154.0–478.6 ms). These bounds assume free setup, cancellation and replay. Each other board's figures appear below.
- **Clean-up.** Of 785 eligible attempts per round, 352 committed and 433 rolled back. There were 762 pairs of successive eligible attempts. A worker launched one eligible attempt ahead on the preceding whole-board revision would encounter 344 stale snapshots. In 244 of those pairs the preceding commit’s widened old or proposed copper box intersected the later attempt’s fine-search window. The remaining windows cannot establish independence because the search also reads state outside those boxes. The actual serial work and rollback times are in the CSV and raw reports.
- **Step 22 decision.** Do not advance either candidate as the route to the threefold coldfire/video target on this evidence. For the clean-up estimate, credit the *entire* later route time whenever the preceding eligible attempt rolled back, zero when it committed, and zero for the first attempt. This optimistic model assumes future eligibility is known and successful replay costs nothing. It applies only to one outstanding attempt started during its predecessor and invalidated on any commit. Add the endgame upper bound within the same round and divide by that round’s observed endgame + repair + clean-up time. Even that combined saving is 7.6–8.2% on coldfire and 13.2–16.5% on video. The earlier [one- and eight-thread measurements](../2026-11-23_item13-residual/README.md) provide separate context for the threefold target. This capture has no one-thread arm. A different invalidation policy or a larger future board requires its own evidence.
- **Crew and memory.** Thirteen boards started the existing second-chance/repair crew. Final wait under the crew mutex was zero in all 87 trace runs. Phase drains occurred separately. For example, coldfire recorded 23.9–86.7 ms of exposed phase drain per run. Its seven worker slots peaked individually at 491.5–553.2 MiB in tracked page-pool requests, while video’s three peaked at 1,019.6 MiB each. Each report retains per-array peaks, prepare/sync costs, counts at first discard, and summed active-cancel-to-done duration. The latter can overlap and includes scheduling delay. Process-wide peak private commit and per-slot array peaks describe different scopes. A full per-worker private allocation total and costs for a future worker are unavailable.
- **Timing conditions.** Lee's PC was in use. The takeover operator observed other projects active during the resumed run. Video’s round-two trace/off pair took 342.0948/311.8212 s wall. Both values are retained. The trace/off wall ranges overlapped on 28 boards. On esp_prog, the harness reported the traced variant slower (median 0.1524 s versus 0.1491 s off). These are instrumentation comparisons on one binary. KiCad round-trip DRC was covered by the [qualified head’s CI](https://github.com/lfarrand/hyperroute/actions/runs/45284683100); the PC capture exported DSNs and compared sessions without a new DRC pass on the 29 outputs.

## Per-board results

The time columns show the median [minimum–maximum] over three trace runs. The three-phase sum is calculated within each run. Pairs are rejected seeds with a subsequent whole-net call. Stale/adjacent is the whole-revision one-ahead estimate. Sizes are measured in time or expansions in the accompanying files.

| Board | Endgame pairs | Ideal endgame saving (ms) | Three phases (s) | Clean-up attempts | Stale/adjacent |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 0 | 0 | 0.0000 [0.0000–0.0000] | 0 | 0/0 |
| interf_u | 1 | 2.431 [1.688–2.478] | 3.8624 [3.8354–4.7534] | 36 | 16/35 |
| pic_programmer | 0 | 0 | 0.0636 [0.0449–0.0672] | 8 | 4/7 |
| StickHub | 0 | 0 | 0.1665 [0.1244–0.2022] | 29 | 5/28 |
| multichannel_mixer-unrouted | 0 | 0 | 0.1566 [0.1369–0.3531] | 21 | 12/20 |
| complex_hierarchy | 0 | 0 | 0.0330 [0.0217–0.0559] | 4 | 1/3 |
| kit-dev-coldfire-xilinx_5213 | 3 | 155.416 [115.066–183.906] | 14.4290 [12.4481–19.7691] | 98 | 42/97 |
| video | 1 | 165.102 [154.023–478.600] | 26.9164 [23.0439–73.0346] | 226 | 120/225 |
| cap_chain | 0 | 0 | 0.0000 [0.0000–0.0000] | 0 | 0/0 |
| esp_prog | 0 | 0 | 0.0125 [0.0120–0.0168] | 8 | 5/7 |
| fb_t2q_fresh | 2 | 25.123 [23.448–28.364] | 10.8983 [9.1067–11.1424] | 22 | 11/21 |
| fb_t2q_human | 0 | 0 | 9.8203 [7.3766–10.2540] | 27 | 10/26 |
| fb_t2q_pairs | 2 | 22.630 [20.972–27.962] | 11.4108 [8.9515–12.2411] | 22 | 11/21 |
| fb_t2q_pairs2 | 0 | 0 | 11.8248 [9.8372–12.6603] | 26 | 11/25 |
| flat_hierarchy | 0 | 0 | 0.2562 [0.1885–0.2630] | 8 | 5/7 |
| glasgow_revC | 0 | 0 | 0.0073 [0.0070–0.0075] | 0 | 0/0 |
| haasoscope_pro_max_test | 0 | 0 | 9.1479 [8.1369–9.5209] | 24 | 11/23 |
| lvds_converter_dualclk | 0 | 0 | 0.0342 [0.0286–0.0383] | 8 | 4/7 |
| orangecrab_ext_pll | 1 | 0.103 [0.102–0.143] | 13.7957 [10.8343–14.0178] | 27 | 9/26 |
| qfn_csi_underpad_diff | 0 | 0 | 0.0934 [0.0783–0.0998] | 3 | 0/2 |
| qfn_diffpair_escape | 0 | 0 | 0.0000 [0.0000–0.0000] | 0 | 0/0 |
| qfn_interior_pads | 0 | 0 | 0.0000 [0.0000–0.0000] | 0 | 0/0 |
| qfn_underpad_coupling | 0 | 0 | 0.0000 [0.0000–0.0000] | 0 | 0/0 |
| rp2350_fpga_eensy_prePlane | 0 | 0 | 2.9639 [2.3568–3.0142] | 11 | 1/10 |
| sonde_u | 0 | 0 | 0.0090 [0.0089–0.0128] | 5 | 1/4 |
| splitflap_driver | 0 | 0 | 0.2420 [0.2123–0.2894] | 43 | 14/42 |
| tigard | 0 | 0 | 2.1201 [1.5716–2.1802] | 33 | 16/32 |
| ulx3s | 2 | 5.707 [3.772–5.861] | 10.4561 [8.5749–10.5440] | 77 | 27/76 |
| watchy | 0 | 0 | 0.3891 [0.3356–0.4086] | 19 | 8/18 |

## Reproduction and recovery

The host reported an AMD Ryzen 9 9950X3D2, 16 cores and 32 logical processors. The build used Clang 23.1.6 Release, Ninja and KiCad 10.0.8 on Windows. Executable SHA-256 was `efdaa4df1ca84759e309322ee474f00a2f1def2241b8f188ab0714ab6961203a`. See the [PowerShell launch commands and field definitions](../2026-11-23_item13-residual/README.md#run-the-29-board-residual-phase-capture-on-lees-pc).

The initial launcher stopped at about 00:29 UTC during round two's video off run. The original directory was preserved. Recovery kept the first 50 complete pairs (100 runs), then started again at video trace with the same executable, DSNs, project rules and rotation. It ran the remaining 74 slots serially. The superseded video trace had the same session, phase work and ordered attempts as its replacement. The capture finished at 07:19 UTC and the takeover operator released the PC slot at 07:23 UTC.

- [boards.csv](boards.csv) gives per-board medians and ranges for wall/CPU/router time, both second chances, all three target phases, candidate savings, rollback, cancellation, waits and memory. Replica pool minimum/maximum range over slots and rounds. A blank means there was no replica.
- [reports.zip](reports.zip) contains all 174 router reports, raw harness rows, summary, overlap calculations, input/rule manifest, original launch command, recovery driver and logs. SHA-256 is `9a4f5d2a6d21954c769595dce36a6e3682059589e2a028ac49070ac9125fc284`. Unpack to an empty directory. From the checkout, run `python tools/endgame_overlap.py --require-residual <unpacked>/ab` and compare the parsed JSON with `<unpacked>/overlap.json`.
- The full local archive is `D:/hr-endgame-1962cab5-20261124-000001/pc-evidence.zip`, SHA-256 `e501cb43cef97c4cc65cd2e3e0e1fa9c89dfadd61868966f4696e29a6df931ad`. It also preserves the executable, configure/build metadata, exported inputs, sessions and interrupted snapshot. All 29 exported DSNs and 174 canonical sessions were rehashed during verification. Session hashes use `ab_bench.session_hash`, which omits the filename-bearing session and base-design headers.
