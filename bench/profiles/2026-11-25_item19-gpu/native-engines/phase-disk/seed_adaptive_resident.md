# Resident suffix of video window 19,903

The C++ host run reproduces the 223,692 accepted keys from pop 8,193 through the goal at pop 231,884. It computes 390,759 planar offers and 276,724 via offers. Every offer matches the scalar capture in node, priority bits, label cost bits, parent, generation, direction, flags, and distance since the last via. The independent window digest covers the accepted sequence. The suffix digest is `3f5fb592b59fce6cdbb06dac9baf9c8f7274fecd951cc3dea264edc027d802dd`.

| Check | Resident host result |
| --- | ---: |
| Heap before and after coarse activation, at 8,192 accepted | 9,278 → 5,848 |
| Accepted with coarse field | 122,880 |
| Heap before and after fine activation, at 131,072 accepted | 182,665 → 81,592 |
| Accepted with coarse and fine fields | 100,812 |
| Raw pops, including 158,529 stale pops | 382,221 |
| Peak live queue entries | 190,736 |
| Exit labels / flags-only nodes / queue keys | 339,041 / 56 / 190,037 |
| Goal / path nodes / touched window edge | 1,837,118 / 498 / no |

## What runs on the resident lane

The input includes the first activation's entry queue, 14,040 initial labels, the fixed flags, the initial site cache, and immutable lookup tables. The kernel marks live nodes from the open heap and rebuilds it once per activation. A binary min-heap compares the combined float priority and node ID. Planar neighbours and via target layers are enumerated from each popped node. The label table, heap, stage, rebuild cursor and parent-chain cursor persist between dispatches. One work unit handles one pop with bounded neighbours and spacing checks, one rebuild mark or slot, one diagnostic key copy, or one path node.

The packer reads the observed cells and the scalar heuristic field by stage and node. It also reconstructs both sets of activation heuristics from the original rekey parameters and per-node samples. A total of 3,577 first-stage values used only at rekey extend the 409,133 observed field atoms to 412,710. Each query's recorded label cost and the reply files are unused by the packer. The live loop computes priorities from its own labels.

The selector here is retrospective. Future demand supplied the table coverage. A live selector still needs a way to prepare these fields and geometry values at handoff. In particular the fine backward search creates 24,468 additional exit-cache rows that forward execution never visits. All 182,648 forward-visible site records match the scalar exit. Backward field construction, its cache mutations, router integration and hardware timings remain separate work.

## Which costs the capture exercises

This second-chance search uses net 331, four layers, a single-cell track footprint, soft occupancy penalties and nonnegative history. Planar step lengths are 1 and binary32 √2. The captured bend table uses 0, 0.25, 0.5 and 2. Track cost adds the bend to the step multiplied by `(1 + history) * (1 + 1000 * occupancy)`. Of the emitted track offers, 25,945 use positive occupancy and 23,159 use positive history.

Via cost uses 24.229921340942383 times the same multiplier with the larger of site and target-cell occupancy. Of the emitted via offers, 221,016 use positive occupancy and 13,480 use positive history. Cell occupancies span 0–2 and history spans 0–9.5. The recent-via check walks up to 12 parents when required, at grid pitch 90.71428571428571 and spacing 889. The lane rejects 4,347 of 147,278 spacing checks. The scalar site's geometric occupancy inputs cover 91,686 distinct sites over 180,475 calls, including 33,197 blocked replies.

The 326 blocker-edge checks and two terminal-edge checks reduce to 316 stable directed keys indexed by source, direction and callback kind. Every captured edge reply allows the step. The lane also implements a blocked-edge response, but this window supplies no scalar instance of one. Both edge and via lookup tables had zero conflicting keys. Neck, hard occupancy, multi-cell footprints and corridor filtering lie outside this replay.

## Inputs, controls and return

| Bytes | Meaning |
| ---: | --- |
| 19,513,248 | Six little-endian input files, excluding the JSON manifest |
| 25,432,960 | Initial buffer uploads, including labels expanded to the sparse domain on the host |
| 33,126,240 | Allocated buffer bytes without the diagnostic streams |
| 38,526,712 | Independent comparison bytes across 12 streams, used by the verifier |
| 132,340,576 | Allocated buffer bytes with the full diagnostic streams |
| 38,674,928 | Extra diagnostic buffer readback in audit mode |
| 112 + 1,992 | Final state plus path readback |
| 2,004 | Serialized exit with row, edge flag, found flag and 498 path IDs |

At quota 1,024 the ordinary run used 1,319 dispatches and 5,276 bytes of status polls. The audited run used 1,404 dispatches and 5,616 bytes of status polls. Each launch also passes 668 bytes of argument fields on the measured 64-bit host ABI. That figure excludes runtime and driver overhead. The single serial lane establishes correctness and provides a hardware comparison point.

A missing or contradictory input returns its reason, node, stage, cursor and last accepted ordinal. The host keeps the original checkpoint for scalar restart and discards the partial result. Removing the first demanded uncached via returned at row 15,714. Removing the first directed edge returned at 26,035. Removing a fine field returned during the second rebuild at 131,072. Conflicting via and edge controls returned at the same rows. A shuffled entry queue at quota 73 reproduced every output over 19,688 dispatches. Flipping one output priority bit identified offer index 12,345 at accepted row 12,073 and byte offset 345,668.

## Reproduce

Run these commands from this directory, with the build and result directories in a private cache. The packer accepts the filed scalar ZIP or its original capture directory. The comparison program opens the scalar controls after the native process exits.

```sh
python3 -B seed_adaptive_resident_pack.py seed_adaptive_crossing.zip "$cache/input"
c++ -O2 -std=c++20 -ffp-contract=off seed_adaptive_resident.cpp -o "$cache/resident"
python3 -B seed_adaptive_resident_launch.py "$cache/resident" "$cache/input" "$cache/host" 1024 --audit
python3 -B seed_adaptive_resident_verify.py seed_adaptive_crossing.zip "$cache/host"
python3 -B seed_adaptive_resident_test.py "$cache/resident" "$cache/input" seed_adaptive_crossing.zip "$cache"
```

Use ROCm HIP's compiler for a physical Radeon run. The kit contains both native sources, the six prepared inputs and manifest, and the process launcher.

```text
hipcc -x hip -O2 -std=c++20 -ffp-contract=off --offload-arch=gfx1201 seed_adaptive_resident.cpp -o resident.exe
python seed_adaptive_resident_launch.py resident.exe input new-radeon-audit 1024 --audit
python seed_adaptive_resident_launch.py resident.exe input new-radeon-run 1024
```

The program writes device identity, input preparation, allocation/upload through synchronization, dispatch including status polls, result return, audit and file-write clocks. The launcher records process creation through exit. The host validation build passed AddressSanitizer and UndefinedBehaviorSanitizer. The Mac HIP device front end emitted gfx1201 AMDGPU kernel IR for the same loop. See [the filed host result and control hashes](seed_adaptive_resident.json).
