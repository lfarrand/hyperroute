# Exact parallel search on 190 captured video windows

One 32-lane GPU group owns each four-layer window and runs its search to completion. Within a window, the lanes keep one outstanding priority per node in 32 indexed heaps. A wave reduction selects the smallest (binary32 priority, node index) pair. Lanes then relax track neighbours concurrently, finish those updates before checking the path for recent vias, and relax eligible via destinations. Parent pointers stay on the device through path recovery. Each lane owns every write to its heap. The shared search code runs in both native Metal and HIP.

Assigning a site to lane `(x + 5*y + 8*layer) modulo 32` puts the eight track neighbours at distinct offsets ±1, ±4, ±5 and ±6. The other three layers at that coordinate have offsets 8, 16 and 24. Thus all track destinations can be updated together, and the via destinations can be updated together after the path-dependent check. Using the low five bits of the linear node index instead would collide in 290 first-pass and 6,632 congested groups of successful offers. An initial layer multiplier of 11 collided in 698 and 2,928 groups. The selected layout had zero such collisions in all 155,844 groups of successful neighbour offers. Initial seed insertion is outside these counts.

| Captured video workload | Windows | Accepted pops | Stale pops in original radix queue | In-place priority decreases | Highest simultaneous entries in any one lane |
|---|---:|---:|---:|---:|---:|
| First negotiation pass | 30 | 14,431 | 10,931 | 15,051 | 170 |
| Congested later passes | 160 | 152,626 | 115,478 | 168,533 | 196 |

The host model, M4 Pro, M5 Max and RX 9070 XT recovered every captured path, window-edge result and accepted expansion count. Every accepted 64-bit key from the three GPUs matched the live-order oracle at the same position. The check rebuilt the original heap from its captured operations and checked each recorded pop against an independent minimum heap. The indexed search itself consumes only the frozen graph and seeds. The expected path and priorities are used afterwards for verification. All captures used four layers and a fixed heuristic. Reopening under pathmax, rekeying a changing heuristic, expansion budgets and fallback in the live router still need qualification before this algorithm could replace its queue. [Per-window checks, complete accepted-key streams, binary pins, timing journals and both lane layouts](verified-window-results.zip)

## StudyPC timings

Each measured trial ran the complete batch on prepared captured inputs after one warm-up in the same process. Seven shuffled rounds ran serially on the Ryzen 9 9950X3D2 and RX 9070 XT, with the PC available for ordinary use. Values are milliseconds, median [minimum–maximum]. The one-worker CPU replay uses the production radix heap and recovers and checks the paths. On the Radeon, each group recovers its paths, and a second kernel packs all returned paths into one transfer. The timed GPU modes return counts, expansion fingerprints and recovered paths. Full per-pop traces were transferred during a separate audit.

| Captures presented together | CPU radix search | Radeon with resident inputs | Radeon including input upload |
|---|---:|---:|---:|
| 30 first-pass | 0.852 [0.820–1.053] | 16.496 [16.290–24.649] | 19.224 [17.985–25.974] |
| 160 congested | 12.387 [10.459–13.801] | 60.649 [58.744–95.604] | 65.310 [62.006–67.191] |

The Radeon resident search took 19.4× the CPU time at the first-pass medians and 4.9× on the congested batch. Both device timings include kernel launch, search, packing and readback. The second also uploads the window metadata and cell fields. Neither includes constructing the snapshots, allocating scratch, launching a router process or queueing until multiple windows become available. Only 1,529 and 11,497 path nodes respectively came back in the packed transfer. The persistent device search remains expensive even with every captured window available up front. Real scheduling supplied 25 groups for the 30 first-pass requests and 159 for the 160 congested requests. A useful next isolation is the repeated retrieval of per-lane heap minima during search, which still reads global storage while other lanes are updating neighbours. Whole-route speed comparisons are under [static via permissions](../via-owners/README.md).

## Reproduction

Build the host oracle from `../../forward-batches/cpu.cpp` with `-DHR_INDEXED_QUEUE -std=c++20 -O3 -ffp-contract=off -I<repo>/src`. Run `../queue-replay/check_indexed.py SUITE HOST_ORACLE CAPTURE_DIRECTORY QUEUE_TRACE NEW_JSON`; it hashes the inputs and checks every accepted pop and path. Add `--device-trace FILE` to compare a GPU audit pop by pop.

For Metal, compile `search.metal` with `xcrun -sdk macosx metal -fno-fast-math -ffp-contract=off -c` and link the AIR with `xcrun -sdk macosx metallib`. Compile `check_metal.mm` as C++20 with ARC, Metal and Foundation. Run the checker with the metallib, output trace path and that suite’s input files in filename order. The Mac mini supplied correctness evidence only.

For the StudyPC test, [study.ps1](study.ps1) and [screen.py](screen.py) build the C++20 host and TheRock HIP programs and run the two pinned suites. Its source zip contains this directory under `native-engines/indexed-search`, the existing forward replay and window reader under `forward-batches`, the CPU `astar_heap.hpp`, the earlier `pc-refill-replay.json` manifest and the checked Metal records as `checked-mini-first_pass.json` and `checked-mini-congested.json`. The screen refuses changed inputs, binaries and audit streams on resume.

## Keeping the minimum priority in each lane

The private-root experiment stores the first key of each lane's indexed heap in a lane-local variable. The rest of the heap and every node's heap position still use the original layout. Each lane updates its own minimum during insertion, priority decrease and removal. The wave can then select the next expansion from lane-local minima. Build either native kernel with `-DHR_INDEXED_PRIVATE_ROOT` to enable it. The scope of the C++ variable gives the compiler the opportunity to keep it in a register.

The original CPU queue traces show how often a lane had a root to read when selecting an accepted pop. Nearly all lanes were occupied. The new M4 Pro kernel returned every accepted 64-bit priority in its original order, every recovered path, expansion count and edge flag on the 190 windows. [Source-level read counts](root_traffic.py) · [Complete GPU key streams, per-window counts and build pins](m4-private-root.zip)

| Video windows | Accepted pops | Nonempty lane roots examined by the original selection | Mean nonempty lanes out of 32 |
|---|---:|---:|---:|
| First pass (30) | 14,431 | 460,952 | 31.94 |
| Congested (160) | 152,626 | 4,882,237 | 31.99 |

These counts describe source-level accesses. Caching, coalescing and compiler register allocation determine the actual device traffic. The [StudyPC comparison](after-planar.ps1) uses the November 26 nightly toolchain to build both arms and verifies all paths and accepted keys before timing. Seven [interleaved rounds](root_screen.py) per suite compare resident inputs, path packing and readback. This isolates the heap change on frozen searches.

An independent [host test](check_lane_heap.cpp) applied 24,000 seeded operations to each heap variant, checking each slot and the minimum against an ordered set. With the private root enabled, the original device-memory slot retained its poison value throughout. Both variants passed on the M4 Pro with AddressSanitizer and UndefinedBehaviorSanitizer.
