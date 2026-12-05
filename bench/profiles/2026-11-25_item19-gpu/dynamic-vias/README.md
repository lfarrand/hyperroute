# Dynamic via occupancy during routing

The router checks whether a via disk would overlap copper already in the occupancy map. The map changes as nets are ripped up and restamped. This experiment caches the exact disk maximum per via class during negotiation and a separate occupied bit during hard routing. The normal CPU loop still handles soft-margin multiplicity. Each change to an input tile invalidates the neighbouring output tiles within reach of the largest disk. The probe runs on one worker with speculation disabled.

Three alternatives share the same original router and project rules. The first remembers individual CPU answers. The second gathers a tile and its halo and computes the answers for all 256 sites on the CPU. The third sends that same batch to the GPU. Batches flush after 96 distinct pending tiles or 4,096 misses within a class and occupancy mode. In verification mode every cache hit is compared against the scalar production loop.

## Complete video correctness check

On Apple Silicon the CPU tile implementation served 144,354,733 of 225,637,078 eligible queries from the cache (64.0%). It filled 980,958 tiles across 20,008 flushes. Verification found zero mismatches. The complete route had 37,011 searches, 715,031,871 expansions and 1,347 of 1,458 connections. Its canonical session hash matched the earlier KiCad 10.0.8 import with zero new violations. This checks the invalidation scheme independently of GPU execution. [Verification record](cpu-verify.json) · [KiCad import](../native-via/kicad.json)

To reproduce, apply `integrate.py` to a clean isolated copy of `cf53e5e` with the neighbouring `native-via` directory present. Compile `glslc -O dynamic-vias/dilate.comp -o dilate.spv` and build the isolated router with Vulkan in Release. From the directory holding the shader and `build/hyperroute.exe`, run `python dynamic-vias/route_ab.py <repo> <StudyPC-input-capture> routes ecc83-pp StickHub video`. Keep `route_checkpoint.py` in the parent of the script directory. The driver runs a GPU verification route followed by three rotated rounds of the scalar, memoized, CPU-tile and GPU-tile routes. Add `--resume` to recover verified, completed trials from that directory.

## Reusing mapped memory and overlapping work

The transfer experiment reuses a coherent Vulkan buffer and descriptor across batches. One arm waits for the GPU at each submission. Another keeps a single batch in flight and lets the CPU answer misses, polling the fence every 256 eligible queries. Each submitted tile carries its revision. On readback, a changed revision discards that tile. Different completion times may change cache-hit counts. Route, search and expansion counts must agree in every trial.

Build from a fresh copy with the same commands. Add `--transfer-screen` to the driver and use a separate results directory. It verifies the synchronous and asynchronous implementations, then rotates scalar CPU, CPU memoization, original Vulkan allocation, persistent synchronous Vulkan and asynchronous Vulkan. The [targeted GPU check](check_async.cpp) uses 96 tiles with partial board edges and two different disk sizes, across soft and hard occupancy. It changes an input next to a tile boundary after submission. On the Apple M5 Max, both modes retained the correct values. The asynchronous path discarded all 18 stale tiles across two batches.

On a complete video route on the M5 Max, the asynchronous GPU and CPU cache together served 132,716,281 hits from 225,637,078 eligible queries. The scalar loop verified every hit. Of 1,350,040 submitted tiles, 21,423 had changed by readback and were discarded. All 715,031,871 expansions, all 37,011 searches and the canonical session matched the scalar control. [Full-route verification](async-verify-metal.json)

On StudyPC the first Radeon implementation also passed full verification. On video it issued 20,008 GPU dispatches and matched the scalar result on all 144,354,733 cache hits. All three sessions matched the KiCad-checked hashes. Verification includes redundant CPU calculations, so its process time is excluded from the timing comparison. [Three Radeon verification runs](pc-verify.json)

## Keeping the board maps on the GPU

The resident-map shader reads from two padded occupancy rasters in a persistently mapped buffer. A batch supplies output-tile origins and disk offsets. The CPU checks the input-tile revision before copying any tile needed by the batch, including neighbouring tiles that the via disk reaches. Different via classes share a raster within each occupancy mode. A buffer resize invalidates both mirrors.

On an entire video route on the M5 Max, this reduced host writes to GPU input memory from 2,658,672,400 to 803,997,080 bytes (69.8% fewer). These are software counts of stores, including the initial raster clear and batch metadata. Actual bus traffic and elapsed speed require separate measurements. Both variants submitted 20,008 batches, checked the same 144,354,733 hits against the CPU and produced the reference session and expansion count. [Complete verification records](resident-verify-metal.json)

Compile `glslc -O dynamic-vias/resident.comp -o resident.spv` alongside `dilate.spv`, then use `route_ab.py --resident-screen` with the normal arguments and a new results directory. It interleaves scalar CPU, persistent packed inputs and resident-map GPU. Compile [the focused GPU test](check_resident.cpp) with the generated source's `src` directory and Vulkan, then run it with `resident.spv` as its argument. It checks unchanged and edited tiles, both occupancy modes, partial board edges and buffer growth.

## Scalar, CPU memoization, CPU tiles and Vulkan tiles on StudyPC

Three interleaved rounds on the Ryzen 9 9950X3D2 and Radeon RX 9070 XT with Clang 23.1.6 Release, one routing worker and large pages requested. StudyPC was available for normal use. Each cell gives the complete process time in seconds as the median [minimum–maximum]. Verification runs are excluded from timing. [All trials](dynamic-routes.jsonl)

| Board | scalar | memo | cpu-tiles | gpu |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.118 [0.117–0.118] | 0.119 [0.116–0.120] | 0.117 [0.114–0.123] | 0.239 [0.238–0.244] |
| StickHub | 1.311 [1.280–1.330] | 1.310 [1.278–1.313] | 1.352 [1.342–1.381] | 1.608 [1.585–1.609] |
| video | 121.611 [118.298–122.343] | 118.686 [118.327–122.183] | 127.093 [126.528–128.134] | 136.190 [135.278–136.489] |

The original Vulkan tile implementation took longer than the scalar CPU on each of these three boards. Video took 12.0% longer by the median despite its 144.4 million cache hits. Filling tiles on the CPU also took longer on video and StickHub. The simpler per-cell CPU cache overlapped the scalar range on all three. Every one of the 39 recorded sessions and reports was rechecked against its saved row. The hashes matched the earlier KiCad imports. The next paired tests isolate the effect of Vulkan allocation, waiting for readback, and repacking unchanged input regions.

## Reused Vulkan buffers and asynchronous readback on StudyPC

Three interleaved rounds on the Ryzen 9 9950X3D2 and Radeon RX 9070 XT with Clang 23.1.6 Release, one routing worker and large pages requested. StudyPC was available for normal use. Each cell gives the complete process time in seconds as the median [minimum–maximum]. Verification runs are excluded from timing. [All trials](transfer-routes.jsonl)

| Board | scalar | memo | gpu | persistent | async |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 0.135 [0.040–0.137] | 0.130 [0.046–0.132] | 0.255 [0.167–0.257] | 0.252 [0.162–0.258] | 0.253 [0.165–0.257] |
| StickHub | 1.329 [1.292–1.331] | 1.315 [1.253–1.349] | 1.685 [1.637–1.705] | 1.593 [1.567–1.668] | 1.550 [1.516–1.593] |
| video | 124.380 [119.684–140.786] | 124.117 [120.409–125.530] | 143.206 [137.312–151.906] | 132.365 [132.139–139.071] | 131.772 [131.614–136.857] |

All 51 saved reports and sessions matched the scalar work and canonical output for their board, including the three sessions previously imported into KiCad. On the captured video DSN, asynchronous transfers reduced the Radeon median from 143.206 to 131.772 s. The original GPU and asynchronous ranges were disjoint. The scalar range overlapped the asynchronous range. On StickHub and ecc83-pp even the lowest asynchronous time exceeded the highest scalar time. The resident-map screen tests whether keeping the input raster on the device saves more of that cost.

## Resident board maps on StudyPC

Three interleaved rounds on the Ryzen 9 9950X3D2 and Radeon RX 9070 XT with Clang 23.1.6 Release, one routing worker and large pages requested. StudyPC was available for normal use. Each cell gives the complete process time in seconds as the median [minimum–maximum]. Verification runs are excluded from timing. [All trials](resident-routes.jsonl)

| Board | scalar | persistent | resident |
|---|---:|---:|---:|
| ecc83-pp | 0.040 [0.038–0.043] | 0.200 [0.164–0.202] | 0.173 [0.159–0.174] |
| StickHub | 1.234 [1.193–1.323] | 1.612 [1.465–1.628] | 1.524 [1.507–1.646] |
| video | 122.628 [119.217–124.415] | 132.872 [132.347–137.161] | 131.932 [131.604–132.855] |
