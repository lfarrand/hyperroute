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
