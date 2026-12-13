# Whole-route CPU and Radeon profile

[Open the interactive timing graph](routing-hot-paths.html) · [One-page overview](timing-overview.svg) · [Raw profiles and sessions](studypc-video-profile.zip)

The graph follows the installed KiCad video demo from launching HyperRoute with its saved DSN to writing the SES and JSON report and exiting. StudyPC was available for normal use. The build used the native staged HIP engine on the Radeon RX 9070 XT, one routing worker on the Ryzen 9 9950X3D2 and large pages. Source was `713f6a19db16e4ba62696208636818c928d58666` with the isolated diagnostic applied. Host Clang was 23.1.6 and TheRock AMD Clang was 24.0.0git (522f87a). The exact input, rules, binaries and native module are identified in the checked records.

## Measured on StudyPC

All three light profiles reproduced the scalar session, 1,347/1,458 connections, 37,011 searches and 715,034,267 expansions. Median process time was 128.170 s (127.732–128.737 s). On that run, 15 negotiation passes took 82.840 s (64.6%), second chance 23.265 s, cleanup 10.646 s and endgame 10.341 s. Across 7,113 submissions the HIP upload, kernel and download events accumulated 0.608, 0.631 and 0.513 s respectively. CPU routing overlaps those events.

The independent sample measured 132.625 s of routing-thread CPU time over 134.495 s elapsed. Of 8,645 observations, 39.5% landed directly in `search_window`, 14.2% in radix-heap pop and 12.9% in via checks. The sampler missed two reads. LLVM resolved 8,585 observations to 380 source-line entries. The archive retains the first sample, whose Windows symbol lookup left all 8,368 observations unresolved, and the replacement run’s raw relative addresses and resolved rows under `sample-v2`. Both sampled routes matched the scalar session and work.

Full CPU hooks recorded 8,138,081,065 calls, 587 functions and 992 caller–callee pairs. Instrumentation increased elapsed time to 407.166 s. For example, the search heuristic at `router_search.cpp:1145` accounted for 59.224 s exclusive in the hooked run. Use the independent sample to estimate ordinary CPU shares. This profile covers the video board and does not qualify an end-to-end speedup.

## How to read the nodes

* **Whole route** shows the middle of three whole-process measurements. Each node's range covers all three. The program has 36 chronological stage intervals on video, including each negotiation pass. External timing also covers process launch and exit. Time outside the internal clock is reported as one process-boundary interval. Profiler output is shown separately.
* **CPU functions** lets you inspect a function and follow its actual callers and callees. Function nodes show exclusive time and the call count. The connections to other functions show cumulative inclusive time for that call pair. Recursive or nested inclusive times can count the same interval more than once.
* **GPU work** shows CPU calls to open, pack, submit and poll, along with elapsed stream-event intervals for uploads, pricing kernels and downloads. Every HIP submission is timed. These intervals can overlap CPU work. Their sum measures stream activity and does not measure time the CPU would recover if the GPU were faster.
* **Independent CPU sample**, under CPU functions, checks the hotspot ranking on a run without per-call hooks. It samples the initial routing thread with a requested 5 ms wait between observations, records samples with advancing thread cycles, and reports source locations from the executable’s PDB where LLVM resolves them. Estimated seconds allocate measured thread user plus kernel CPU time in proportion to sample count. This is statistical attribution. The raw sample identifies waiting, missed and unresolved observations.

Colours use nine bands of elapsed share. Light, medium and dark green begin at 0%, 0.01% and 0.1%. Light, medium and dark amber begin at 0.5%, 1% and 3%. Light, medium and dark red begin at 5%, 10% and 25%. Values and percentages accompany the colours. CPU hook nodes use the hooked process as denominator. CPU samples use main-thread CPU time. Stage and device nodes use the corresponding whole process.

## Coverage and timing controls

The isolated build places high-resolution counters at CLI boundaries and at every router phase transition. The CPU-function build adds Clang entry and exit hooks to every function emitted after inlining in the core and native GPU host library. Its bounded call stack records exact call counts, elapsed ticks and child ticks for each caller, callee and entry stage. Only the single routing thread arms the hooks. Inlined code is charged to its enclosing function. CPU samples expose individual hot source lines. Driver internals and device instructions inside the pricing kernel are opaque. KiCad's external DSN export, SES import and DRC are outside the CLI process.

The phase builds retain identical GPU profiling but omit per-call CPU hooks. Each HIP batch uses events around the actual upload, pricing kernel and download. CPU hook overhead is measured by comparing complete profiled runs with and without those hooks. Each timed route must reproduce the independent scalar canonical session and work. A small ecc83-pp fixture checks Windows symbols, balanced function entry and exit, complete GPU event collection and stage-clock accounting before the full run.

## Reproduce on StudyPC

Apply the diagnostic to a separate checkout and keep the build directories outside it. Set up the Visual Studio developer environment and the existing TheRock runtime. In PowerShell, substitute the actual source path.

```powershell
$sourceTree = 'D:/path/to/isolated-source'
$profileDir = 'bench/profiles/2026-11-25_item19-gpu/native-engines/whole-profile'
python "$profileDir/instrument.py" $sourceTree
cmake -S $sourceTree -B light -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_NATIVE_GPU_PROFILE=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT=C:/TheRock/build -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_PROFILE_CALLS=OFF '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
cmake --build light --target hyperroute
cmake -S $sourceTree -B calls -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_NATIVE_GPU=ON -DKR_NATIVE_GPU_PROFILE=ON -DKR_GPU_ENGINES=hip -DKR_ROCM_ROOT=C:/TheRock/build -DKR_HIP_ARCHITECTURES=gfx1201 -DHR_PROFILE_CALLS=ON '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe'
cmake --build calls --target hyperroute
python "$profileDir/run.py"
```

The trial driver uses the pinned inputs and scalar reference already saved under `D:/hr-gpu-item19-a6b3dc2`. The independent sampler builds with `clang++ -O2 -std=c++20 sample.cpp -lpsapi -o sample.exe`. Launch it with a fresh output TSV, the absolute path to the light router, and the same video arguments as the driver. Keep the executable and adjacent PDB together. Run `python resolve_sample.py sample-v2.raw light/hyperroute.exe sample-v2.tsv` with LLVM’s symbolizer on PATH for the function and source-line summary. Set `HR_GPU_ENGINE=hip` and `HR_TIMELINE` to a fresh TSV path. The graph can be rebuilt from the checked archive using `python graph.py studypc-video-profile.zip`, followed by `python overview.py` for the vector export.
