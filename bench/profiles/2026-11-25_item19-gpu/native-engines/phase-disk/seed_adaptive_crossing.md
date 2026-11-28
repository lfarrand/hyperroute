# Video window 19,903 crosses both heuristic activations

A single-worker CPU route on the Apple M5 Max captured the complete forward suffix of net 331 during second chance. Starting immediately after the first rekey, an offline binary min-heap replay recovered all 223,692 remaining accepted keys, 158,529 stale pops and 667,483 offers in order. The 498-node path matched the earlier independent CPU path byte for byte. This is a correctness capture for this window. [Raw capture](seed_adaptive_crossing.zip) · [Replay](seed_adaptive_crossing_replay.py) · [Filed counts](seed_adaptive_crossing.json)

| Boundary | Observed and checked |
| --- | --- |
| After 8,192 accepted pops | Generation 19,904, 14,040 current-generation labels, 58 flags-only nodes and 107,145 sparse via-site records. The coarse rekey drained 9,278 heap entries and returned 5,848 keys. The smallest was 14124188751074847513, with 5,847 still pending after popping it. |
| After 131,072 accepted pops | The fine rekey drained 182,665 entries and returned 81,592 keys. Both rebuilt queues matched the independent rekey-field captures, including every pending ID, its current cost and its replacement priority. |
| Forward work | 390,759 track offers and 276,724 via offers. The replay checked every resulting node record, 1,131,296 heuristic probes, 326 blocker-edge and two exact terminal-edge calls, and 180,475 via queries. The parent walk reproduced 4,347 via-spacing rejections. |
| Goal at pop 231,884 | All 339,041 current labels, all 56 remaining flags-only nodes and all 190,037 unpopped keys matched the exit snapshot. The path stayed inside the window boundary. |

The replay recomputes candidate cells, costs, legality branches, requests, via spacing, offers and heap operations. It consumes captured edge-intersection and via-occupancy replies and sparse heuristic values. Both activations use the earlier captured heuristic parameters and samples to independently recompute pending priorities. The backward fine-field construction also calls the router's via checker. The exit snapshot contains 207,116 via sites, of which the entry state and forward replay explain 182,648. The other 24,468 have recorded final occupancy values. Their individual backward writes and order remain unverified. [Independent rekey capture](m4-live-rekey-fields.zip) · [Checkpoint control](m4-frontier-handoff.zip) · [Independent path and key streams](m4-path-only-exit.zip)

All 22,410 ordered window digests and modes matched the original scalar route. All 22,410 digests also matched the separate CPU path capture. The complete logical board report matched both controls at 37,011 searches and 715,034,267 expansions. A fresh same-export import with KiCad 10.0.8 reproduced 1,347 of 1,458 connections, 5,371 tracks, 707 vias and zero new DRC violations. The archive includes the raw report, session, log, build configuration, actual source hashes, binary, process censuses and import record. [Verifier](seed_adaptive_crossing_verify.py)

## Reproduce

From this directory, run the checks with Python 3.10 or later. The tests also change a checkpoint generation and an edge request to check that the replay rejects each.

```sh
python3 -B seed_adaptive_crossing_test.py
```

For a new capture on the Mac, use the retained pinned video export and its stripped board and project. Give the runner a new cache directory and use the routing and KiCad slot for the route and import. The build reconstructs the private scalar source from the base archive and overlays the observer. The archived compile commands record the actual compilation flags. [Build and run](seed_adaptive_crossing_run.py) · [Scalar source archive](m5-seed-edge-demand.zip)

```sh
capture="$HOME/Library/Caches/hyperroute-item19/seed_adaptive_crossing_new"
python3 -B seed_adaptive_crossing_run.py build "$capture"
python3 -B seed_adaptive_crossing_run.py route "$capture"
python3 -B seed_adaptive_crossing_run.py import "$capture"
python3 -B seed_adaptive_crossing_pack.py "$capture" "$capture/replay.zip"
python3 -B seed_adaptive_crossing_verify.py --archive "$capture/replay.zip" --check
```

## Read the raw streams

Records are little-endian. A heap key consists of a 32-bit node ID below the ordered float priority bits. Each heap snapshot includes duplicates in complete pop order. A node label consists of a float cost, signed parent, generation, direction, flags, steps since the last via, and a padding byte. Site records store the site index, current-generation marker, cached occupancy and own-via bit. The archive stores sparse cell geometry by node and heuristic values by stage and node. The ordered streams retain repeats, including stale pops and probes made during the fine rekey. The replay's struct formats specify each field. [Observer](seed_adaptive_crossing.hpp) · [Replay formats](seed_adaptive_crossing_replay.py)

The capture archive SHA-256 is `b93d8bdcb4dfae06b17f141b849488c849b9148b2cd9a8731556cdd71612379f`. No Windows run or speed measurement was part of this check.
