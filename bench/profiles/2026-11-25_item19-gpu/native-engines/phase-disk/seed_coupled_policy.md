# Coupled first-seed tile and queue policy · 28 November 2026

## Item 29 · selected on training strata

The selected video policy stages up to 128 ordered seed keys and 81 core tiles per command. It extends the seed ray eight tiles in negotiation and four in second chance. On the final six windows of each phase, the scalar trace gives a ceiling of 2,288 negotiation rows and 2,369 second-chance rows. The original 256-key, 81-tile directory gives 1,994 and 2,031 on the same windows. [Per-window scores](seed_coupled_policy_windows.csv)

Each phase used its first six chronological strata to choose among 60 combinations. Tile budgets were 25, 49 and 81, queue capacities were 16, 32, 64, 128 and 256, and ray lengths were 0, 2, 4 and 8. The objective was the sum of consecutive covered rows, capped at 480 per window, through the first missing known read, external queue minimum or denied geometry edge. Equal sums select the smaller tile budget, then smaller queue capacity, then shorter ray. The final six windows were opened after selecting that phase's winner. [All training totals](seed_coupled_policy_training.csv) · [Selection and scoring](seed_coupled_policy.py)

Only the retained keys vote for seed tiles and priority-group centroids. In earlier item 18 the full queue voted, which gives a different direction on some windows. The heap replay uses the first excluded combined priority and node ID as its strict floor. The known reads cover the scalar pop, every offer and heuristic probe, and each in-window planar neighbor read. An occupancy, parent or stale-key read can stop the kernel earlier. [Tile selection](seed_tile_use.py) · [Strict floor and stale-key replay](seed_queue_codec.py)

| Phase and split | Original ceiling | Selected ceiling | Original keys staged | Selected keys staged | Selected rows verified with available tiles |
|---|---:|---:|---:|---:|---:|
| Negotiation, training | 1,620 | 1,786 | 564 | 432 | 1,435 |
| Negotiation, held out | 1,994 | 2,288 | 364 | 364 | 1,772 |
| Second chance, training | 1,826 | 2,280 | 563 | 435 | 1,813 |
| Second chance, held out | 2,031 | 2,369 | 900 | 516 | 2,002 |

The held-out losses matter. Window 18,304 lost 222 verified rows, from 320 to 98. Window 20,316 had previously exhausted the queue in 348 rows. The new directory clips it after 334. Window 20,361 also lost 15 rows. The largest modeled gains require new tile values outside the archive. [Per-window portable replay](seed_coupled_policy_replay.csv)

## Item 36 · built and replayed

The portable diagnostic accepts the environment switch `HR_COUPLED_SEED_POLICY=1`. The host takes the policy from the active phase, copies the live heap, gathers its first keys and the first excluded key, builds the tile directory and uses the existing halo, packet, scalar geometry validation and retirement paths. Clear the variable to run the original full or ring control. Integer floor division on a ray with negative components matches the Python selection. The existing queue wire fields carry the selected keys and floor. [Portable source patch](seed_coupled_policy_portable.patch) · [Archive and patched-source SHA-256 pins](seed_coupled_policy_pins.json)

The kernel checks the entire combined key before reading its node. Equal priorities may continue through lower node IDs. Equality to the external combined key hands back immediately. An empty local queue with an external floor returns the external-key stop. A missing current-generation label or parent returns the fully completed prefix. The current row can already have speculative writes before a missing neighbor or halo read. The adapter publishes complete rows only and reconstructs the snapshot from those rows. The host can cut that prefix further on a geometry denial. The original control at window 4,956 and the selected replay each proposed 480 rows, validated the first 222 and discarded the remaining 258.

The C++ selector reproduced every retained key, floor and tile directory on the 24 original inputs. The unchanged full-directory control reproduced all 24 original proposal headers, stops, rows, probes and geometry masks. For the selected policy the archived full-core images supplied 43–73 of the requested 81 tile records per window. The replay restricted writable tiles to that intersection. Removed core tiles supplied only their recorded occupancy values for halo reads. It matched the scalar rows and probes through every retirement, checked requested geometry through the first denial, and compared the independently reconstructed snapshot for every proposal. Clipping prevents these replays from establishing the full selected directory's retirement count. [Portable kernel harness](seed_coupled_policy_kernel.cpp) · [Capture replay](seed_coupled_policy_replay.py)

Focused cases cover same-priority node ties, exact duplicate keys, a zero floor with an empty local heap, local exhaustion after one row, a missing read after an offer in the interrupted row, missing occupancy, an unstaged parent and a missing generation stamp. On recorded window 13,982 the actual kernel stops at the external floor after 81 pops at capacity 75. At capacity 76 it proceeds to the tile boundary after 156 pops. [Replay tests](test_seed_coupled_policy.py)

Run from this directory on the Mac. The builder unpacks the pinned item 12 archive into a temporary directory, applies the patch, verifies the resulting files and builds the portable CPU router and replay kernel. The build was checked with Apple Clang 21.0.0 and CMake 4.5.1 on arm64. The full 81-tile candidate still needs a coordinated correctness route and fresh KiCad import before a timing trial.

```sh
python3 -B seed_coupled_policy.py
python3 -B seed_coupled_policy_replay.py --build-router
python3 -B -m unittest test_seed_coupled_policy test_seed_queue_codec test_seed_tile_use test_seed_edge_evidence
```
