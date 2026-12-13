# Preparing live A* track costs on the GPU

The first implementation samples the lowest 256 distinct open nodes, prepares eight prospective neighbours per node and lets the CPU continue the same search. It accepts a full cost only when the source node, cost bits, incoming direction and search window still match, within 512 eligible pops. Each legal CPU relaxation can use a GPU result only after the original bounds, corridor, occupancy, clearance and dominance checks. The CPU owns the heap, bends, via spacing, budget, stopping decision and parent writes. This probe targets the default-class single-cell track loop on one worker.

The second implementation sends each distinct destination cell's history and occupancy once. Its result is the multiplier for the cell. The CPU combines this with the live step length, bend and source cost. The multiplier stays valid for that search window even after a source acquires a different parent or the 512-pop horizon passes. Both kernels use the strict addition from the forward-search experiment to preserve the CPU's binary32 rounding. The CPU reference checks every consumed GPU value in verification mode.

## Complete video route on Apple Silicon

The experiment sampled every 32,768 eligible pops. All five routes agreed on the ordered fingerprint of 642,481,426 fine expansions across 22,410 calls, the complete 715,031,871 expansions, 37,011 searches and the canonical KiCad-checked session. The two synchronous controls also matched their packet-use counters. These are correctness and work counts. [Evidence](apple-video.json)

| Preparation | Costs used after CPU legality checks | Uses that queued a node |
|---|---:|---:|
| CPU, complete source label | 8,080,363 | 5,896,668 |
| Synchronous GPU, complete source label | 8,080,363 | 5,896,668 |
| Asynchronous GPU, complete source label | 1,228 | 1,081 |
| Asynchronous GPU, reusable cell price | 2,679,677 | 1,636,093 |

Each accelerator run issued 19,558 packets. Of the 18,315 cell-price packets observed ready during the issuing window, only 72 were observed ready within 512 eligible pops. Of the 2,679,677 prices consumed, 2,676,117 were consumed later than that. Hit counts vary with hardware and completion timing. The trace and session are invariant. This comparison used the initial short-horizon probe and its follow-up with destination deduplication and extended polling. A packet can be discarded when the search ends.

To reproduce, run `python neighbour-packets/integrate.py <isolated-cf53e5e-source>`, then compile `glslc -O -DKR_FORWARD_STRICT -I<isolated-source> neighbour-packets/costs.comp -o costs.spv` and build the source with Vulkan. Set `HR_PACKET_SHADER` to that shader, `HR_PACKET_MODE` to `cpu`, `sync`, `async` or `cells-async`, and `HR_PACKET_VERIFY=1` and `HR_PACKET_TRACE=1` to check costs and the ordered trace. Omit the mode for the scalar control. Use the original video DSN and rules. The [focused test](check.cpp) exercises changed labels, duplicate keys, deduplicated prices and window expiry.

The [StudyPC driver](routes.py) runs two trace comparisons and three interleaved whole-process CPU/GPU pairs per board. It checks the executable, shader, rules and DSN on resumption, compares the saved sessions and work, and excludes verification from timing. The full-suite experiment uses `all --interval 4096 --resume` to offer packets eight times as often as the Apple correctness run.

## Which inputs the 29-board comparison qualifies

The PC timing queue uses the exact saved DSNs from the HyperRoute capture at `1962cab5`. To check their provenance we re-exported all 29 original boards at `cf53e5e` with KiCad 10.0.8. Original board and project bytes matched the StudyPC manifest for every board. The audit disregards only the DSN filename line and line endings. The project-rule arguments matched on all 29. Fourteen boards gained named graphic keepouts or physical pad-clearance records. On video, for example, the saved DSN has one unnamed keepout and the new export has five named graphic keepouts. Four fb_t2q boards also had a different serialized DSN body. [Hashes and per-board feature counts](export-audit.json)

Separately, KiCad 10.0.8 imported all 29 archived round-one scalar sessions into the corresponding saved stripped boards. These historical controls used eight workers at `1962cab5`. On 26 boards the routes introduced zero new DRC errors. The other three had 6 on esp_prog, 24 on ulx3s and 6 on watchy. On rp2350_fpga_eensy_prePlane the old report and the connectivity scorer also disagree on the off-board pad list. The newer PC corpus record reports zero new violations on those three boards. Carrying forward the old result requires the same stripped board, project rules, DSN and canonical session. The queued one-worker GPU comparison has its own scalar control. [All imported references and metrics](archived-scalar-kicad.json) · [Latest corpus record at this experiment's base](../../../history/krt-boards/0006_2026-11-25_pr-98-explicit-pad-binding-on-krt-boards-after-graphics-fixes_b9ea331.json)

Reproduce the input comparison with KiCad Python using `export_inputs.py <archived-capture> <demos-directory> <new-directory>`. For a current-export correctness check, the route driver accepts `--verify-only --router <executable> --shader <shader>`. It records both ordered traces, expansion and search counts, canonical sessions and the GPU's verified cost counters, without collecting wall times. Run `qualify.py <input-capture> <sessions> <output.json> --stem '{board}-0-verify-cells-async'` using KiCad Python with kicad-cli on PATH to import the resulting copper against those exact stripped inputs. The same procedure with `{board}-0-trace-cpu` imports the paired scalar sessions.

The separate current-export verification finished on all 29 boards. All 58 saved sessions matched their paired CPU traces and KiCad metrics with zero new violations. [Current-export inputs, per-board results and imports](current-all-boards.md)
