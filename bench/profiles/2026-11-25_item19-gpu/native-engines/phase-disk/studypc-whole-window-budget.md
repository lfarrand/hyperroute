# Whole-video search budget on StudyPC

The 41.997 s whole-video target requires a larger improvement than halving negotiation and second chance. Applying 3× forward search and 2× block-grid backward activation to all four routing phases gives 53.718 s [52.864–56.721] on HIP with causal placement and free integration. Starting every window on the device reduces that to 50.037 s [49.257–52.810]. All projections keep the same route and assume that the eligible interval can be accelerated in full. [Original six interleaved diagnostic routes](studypc-window-clocks.zip) · [Their KiCad imports](studypc-window-clock-kicad.json)

Each of the six StudyPC runs, one worker and large pages, contributes its own 22,410 measured window clocks. The calculation reconciles every phase, net, bounds and accepted-pop count with the ordered reference. It separates the forward interval from nested backward activation before assigning speedups. The causal rule starts at entry if the last matching net and bounds exceeded 8,192 pops, falling back to the last window of that net when the bounds are new. Otherwise the search crosses to the device after pop 8,192. The history is specific to each phase family. The alternative starts every window at entry. Both include endgame and cleanup. Time in unselected forward work, fine or mixed backward activation, and everything outside windows stays at its measured value. [Window placement rule](frontier-handoff.md) · [Trial partitions and model](studypc-whole-window-budget.json)

| HIP median [full range] | Causal placement | Every entry |
|---|---:|---:|
| Whole process at 3× forward, s | 53.718 [52.864–56.721] | 50.037 [49.257–52.810] |
| Whole process with zero eligible forward time, s | 26.296 [25.874–28.190] | 20.774 [20.465–22.324] |
| Forward speedup required for 41.997 s | 5.240 [5.022–6.199] | 4.136 [4.012–4.649] |
| Maximum average overhead per 480-pop command with zero eligible forward time, µs | 12.312 [10.826–12.642] | 15.711 [14.564–15.941] |

The causal 3× projection halves both target phases in each HIP trial. Median phase times are 34.165 s in negotiation, 4.379 s in endgame, 9.542 s in second chance and 4.544 s in cleanup. Outside all measured windows the complete processes spent 11.945 s [11.759–13.088], including diagnostic output and process overhead. The whole-route projections use each trial’s own clocks.

## Charging the fused host gather

The fused Radeon kernel stops after 480 accepted pops. Three measured prefixes reached that limit. Its result allocation holds 1,024 rows. The kernel limit and scalar window boundaries require at least 1,275,287 causal commands across 8,321 placements. Counting separate ceilings per window also charges a command for each selected empty window. With every-entry placement the lower bound rises to 1,350,799 commands. Earlier geometry exits, scalar fallback work and additional rekeys can raise these counts. The counter covers accepted forward pops. [Per-window enumeration](whole_window_budget.py)

As a sensitivity check, charge each placement the shortest combined host gather and encode from the twelve first handoffs of the completed fused Radeon run (1,056.5 µs), and each additional command the shortest of twelve refills (177.6 µs). These costs were observed at mid-search handoffs. A new entry path, different board, or resident implementation can have different costs. The calculation grants zero time to eligible forward execution, uploads, launches, waits, downloads and audit, and still halves block-grid work. [Actual command clocks](studypc-fused-bound-runs.csv)

Under that fixed-cost assumption the causal whole-process floor at the current cap is 260.100 [259.679–261.995] s. To meet all three targets even with instantaneous forward search, the cap would have to accommodate at least 14,309 [13,546–19,120] pops, and each command would have to fill whenever the window has enough work. With every-entry placement and even one command per window, first gathers alone raise the whole-process floor to 44.450 [44.141–46.001] s. This sets a quantitative reason to test cheaper entry or resident data before another packet-size reduction.

## Individual StudyPC trials

Measured durations in seconds precede the two conditional whole-route projections. Each phase sum uses the negotiation and second-chance times from the same trial.

| Trial | Engine | Negotiation | Second chance | Phase sum | Whole | Causal 3× | Every-entry 3× | Causal minimum cap with measured host costs |
|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 1 | HIP | 78.829 | 21.038 | 99.866 | 120.513 | 56.721 | 52.810 | 19,120 |
| 1 | CPU | 78.328 | 21.585 | 99.913 | 119.915 | 55.948 | 52.252 | 16,648 |
| 2 | CPU | 79.244 | 21.434 | 100.678 | 120.712 | 56.328 | 52.584 | 17,135 |
| 2 | HIP | 75.558 | 20.308 | 95.866 | 114.984 | 53.718 | 50.037 | 14,309 |
| 3 | HIP | 74.422 | 19.989 | 94.411 | 113.189 | 52.864 | 49.257 | 13,546 |
| 3 | CPU | 73.593 | 21.562 | 95.155 | 114.747 | 53.447 | 49.951 | 13,978 |
| Median [range] | CPU | 78.328 [73.593–79.244] | 21.562 [21.434–21.585] | 99.913 [95.155–100.678] | 119.915 [114.747–120.712] | 55.948 [53.447–56.328] | 52.252 [49.951–52.584] | 16,648 [13,978–17,135] |
| Median [range] | HIP | 75.558 [74.422–78.829] | 20.308 [19.989–21.038] | 95.866 [94.411–99.866] | 114.984 [113.189–120.513] | 53.718 [52.864–56.721] | 50.037 [49.257–52.810] | 14,309 [13,546–19,120] |
