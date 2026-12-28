# Can HyperRoute use FTLC? 27 December 2026

**Only for an isolated developer trial.** Rysana's Faster Than Light Compiler (FTLC)
can compile C and C++ programs locally. Its strongest evidence concerns clean builds.
Keep the current compilers for HyperRoute. The Windows target changes which source
paths run, the linker cannot consume the required libraries, and the compiler accepts
the floating-point switch without setting a contraction policy.

| Use | Decision for FTLC 0.4.28 | Reason |
|---|---|---|
| Replace the compiler for the CLI, desktop, required CI or releases | No-go | The build, platform and numerical contracts below are unmet. |
| Ship FTLC, link its code into the engine or run it from a plugin | No-go | No function in the product needs a compiler. This adds a runtime and a distribution obligation. |
| Compile a small, source-only CPU test on x86-64 Linux | Conditional | Use a separate build directory and compare with the supported build. Give the trial no authority over a release or a board. |
| Reuse an algorithm for PCB design | No-go | FTLC optimises programs. It supplies no board model, search policy, field equation or solver. |
| Reuse the build ideas | Conditional | Measure repeated header work and the time from an edit to a passed test first. Existing compilers can test the hypothesis. |

This review covers HyperRoute `59002284c6cc924c28c54bcbd0c85ea4669add48`,
the [architecture](../../ARCHITECTURE.md) and [plan](../../PLAN.md) through item 505.
It adds no plan item. Item 32 already covers compiler, allocator, LTO and PGO experiments.
No measurement here establishes a HyperRoute build bottleneck or a new PCB capability.

## What was checked

- Parallel CLI 1.1.0 used processor `ultra` for
  [run `trun_a9856c0370424028a6130d800287c1fb`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028a6130d800287c1fb).
  [PROMPT.txt](PROMPT.txt) is the input. [REPORT.md](REPORT.md) contains the original
  Markdown with LF endings. The CLI writes no run ID or processor in the Markdown.
  The final HTML comment records them separately. The preceding 31,303 bytes have SHA-256
  `428c636a6fb16a11f198d400c7ed3138ce88b61c260eca7450131a97adb6a3f5`.
- The report used [0.4.27](https://github.com/rysana-os/ftlc/releases/tag/0.4.27)
  at `7e7f8b3c66b0788b1460b643a3eeab1c93bbea28`. I checked the newer
  [0.4.28 release](https://github.com/rysana-os/ftlc/releases/tag/0.4.28), tag and
  [version file][version] at `17864652475cad8da4daf2b5b71571fd75eecd27`.
  The two revisions have identical driver main files and licences. This does not
  establish that they generate identical code.
- I read [Rysana's page](https://rysana.com/ftlc), the
  [HN discussion](https://news.ycombinator.com/item?id=51066178), the linked source,
  target notes, licence, issue reports and the independent measurements below.
  I found no technical paper or reproducible RocksDB harness in the linked product
  page and tagged tree. Treat the other claims in the generated report as unverified.
  I did not install FTLC, compile HyperRoute with it or run a PCB benchmark.

## What the compiler does

1. **Build the compiler.** The [build instructions][build] use C++23, a unity source,
   generated embeds and a library image. A bootstrap path uses GCC 14 or later.
   The release also caches runtime code from training programs. Its own C and C++
   libraries replace the usual system development libraries. The [target list][targets]
   marks only x86-64 Linux stable. Linux arm64, Apple silicon macOS and x64 Windows
   have separate experimental executables. WASI targets require a source build.
2. **Read the program.** The [driver][driver] takes sources together or reads its own
   [objects and archives][options]. An object carries source, absolute paths and macro
   definitions. Treat it as source when handling caches and build artefacts. Do not
   publish it as an ordinary object. The [preprocessor][preprocess] checks include guards,
   namespace context, macro dependencies and nested reads before it reuses earlier work.
   The slogan about reading a header once does not imply simple text concatenation.
   Test translation-unit boundaries explicitly.
3. **Generate code.** The compiler lowers functions into a [block IR][ir] with phi nodes.
   Its [passes][passes] simplify control flow, inline calls, hoist invariants and remove
   dead code. There is a [loop vectoriser][vector], a [worker scheduler][workers] with
   work thresholds and a [register allocator][alloc] that splits live ranges and spills.
   Native backends emit machine code. FTLC writes executables without an external
   assembler and linker in the normal build. Linux output is static. Other native
   targets can use system interfaces. This does not provide general binary compatibility.
4. **Control repeated work.** The default optimisation is `-O3`. Use `-j` to fix the
   build worker count. The optional [build cache][cache] checks the compiler and inputs.
   Keep it separate from the embedded runtime cache. The `--facts` output can explain
   compiler decisions. It cannot explain why the router rejected a via.

## Where the current build fails the compatibility check

| HyperRoute requirement | Verified FTLC behaviour and consequence |
|---|---|
| [CMake](../../../CMakeLists.txt) requests C++20, a static `kr_core`, Threads and separate targets. [Tests](../../../tests/CMakeLists.txt) link Catch2WithMain. | The [differences][diff] specify C++23 even for `-std=c++20`. FTLC can read its own archives. Its [object reader][objects] rejects foreign objects and its [library search][libs] rejects unresolved non-runtime libraries. A prebuilt Catch2 cannot be used. Rebuilding everything from source still needs archive, discovery and language checks. |
| Windows links `ws2_32` and `shell32`. [main.cpp](../../../src/main.cpp) uses wide arguments for board paths. [ccd_domains.cpp](../../../src/ccd_domains.cpp) queries cache topology and [live_view.cpp](../../../src/live_view.cpp) uses Winsock. | The [Windows target][windows] exposes POSIX, defines `__unix__`, omits `_WIN32` and uses an eight-byte `long`. This bypasses those Windows branches. Neither library is on the [runtime list][runtime]. An explicit DLL import, as [suggested on HN](https://news.ycombinator.com/item?id=51072599), cannot by itself restore the SDK, ABI or source selection. |
| The optional ImGui desktop links Direct3D 11 and Win32 or GLFW and OpenGL. The optional ray backend links Vulkan. | These builds need system headers and binary libraries. The [macOS target][mac] also excludes Apple framework headers and dylibs. Keep all of these targets on their supported toolchains. |
| Item 78 isolates AVX2 and AVX-512 exact-copper files from the generic code selected by CPU and OS checks. | FTLC defaults to Haswell on x64. Its [flag rules][diff] group several AVX-512 features. Verify each file's instruction set after the final link. A whole-program flag that raises the minimum CPU breaks dispatch. |
| CI uses coverage, fuzzing and sanitizers. Item 286 checks offline operation. | FTLC documents UBSan only and no `--coverage`. Retain the existing jobs. A local compile needs no hosted service. Stage tools and inputs first, disable upgrades, exclude networked plugins and run the [offline job](../../../.github/workflows/offline.yml) with the network disabled. Account for embedded runtime components in the [dependency list](../../OFFLINE_DEPENDENCIES.md). A successful build alone cannot close item 286. |

### Why floating point needs a separate test

The [accepted option table][flags] includes `-ffp-contract=*`. The [option handler][handler]
accepts that spelling without recording the selected mode. This is no guarantee of separate
rounding. The presence of FMA instructions for explicit operations also cannot establish
that FTLC fuses an ordinary expression. HyperRoute propagates `-ffp-contract=off` to code
that uses inline geometry. A difference of one rounding step in a dot product or in
[search costs](../../../src/router_search.cpp) can change a comparison and the next node.

A short test uses binary64 inputs read at run time. With nearest-even rounding, evaluate
`(1 + 2^-27) * (1 - 2^-27) - 1`. The real product is `1 - 2^-54`, halfway between 1
and the double below it. The rounded product is 1, so separate operations give zero.
An explicit fused operation gives `-2^-54`. Compare the bits and inspect the machine
code for ordinary scalar and vector expressions on x64 and arm64. This is a proposed
test. No FTLC result is claimed.

The [library notes][diff] also warn about last-digit math differences, equal keys,
unordered traversal, seeded distributions and allocation failure. Tests must preserve
the router's node-index tie break and expansion budgets. A different container order
alone does not demonstrate a changed route.

## How much weight to give the speed claims

- **Vendor claim.** [Rysana](https://rysana.com/ftlc) gives geometric means against
  GCC 16 at `-O3` of 405× faster builds, 1.21× faster execution and 1.74× smaller
  binaries. The RocksDB replay shows 1.98 seconds for FTLC, 19 minutes 7 seconds
  for GCC and 15 minutes 57 seconds for Clang. It specifies one thread for the latter
  two. The [thread-count objection](https://news.ycombinator.com/item?id=51069848)
  is justified. The page does not establish matched thread counts, source changes,
  cache state, correctness tests or the full procedure to reconstruct the means.
- **Independent data check.** [Daniel Lemire](https://lemire.me/blog/2026/12/26/a-c-compiler-that-is-40-times-faster-than-gcc/)
  used FTLC 0.4.24 and GCC 16.2 on a Linux Xeon Gold 6548N. I summed the minimum
  column for each compiler across 13 pairs in his [one-worker data][j1]. The totals
  are 4.091 and 168.975 seconds, about 41× for builds. His [driver][bench] uses
  `-O3 -march=native`, a common random-input shim, FTLC with its cache off in one
  command and separate GCC objects followed by a link. He reports five unmodified
  builds and some missing or failed tests. These totals cannot predict an edit cycle.
- **Execution can go the other way.** Lemire reports 8% slower execution on average.
  I checked [all six CRoaring logs][logs] for `and_cardinality` on `weather_sept_85`.
  The best of three was 33,343.3 µs with FTLC and 1,617.4 µs with GCC. Both printed
  3,210,095 as the result. This is one case from an older release. It does not measure
  any HyperRoute operation.
- **Community evidence.** The [HiGHS reply](https://news.ycombinator.com/item?id=51068862)
  reports an eight-thread build in 0.84 seconds for FTLC 0.4.24 against 18.52 seconds
  for Clang unity, after a common workaround. It reports one clean build per setup
  and faster single-file edits with conventional compilers. This counters the idea
  that unity builds alone explain all the difference. I did not reproduce that test.
- **Correctness concerns.** The [header question](https://news.ycombinator.com/item?id=51067932)
  merits a test with different macros and private names in two files. In
  [issue 406](https://github.com/rysana-os/ftlc/issues/406), the reporter got `1 1`
  for two distinct private enums where the expected output was `1 2`. Other reports
  cover [aliasing at high optimisation](https://github.com/rysana-os/ftlc/issues/333),
  [Windows CMake libraries](https://github.com/rysana-os/ftlc/issues/337) and
  [macOS archives](https://github.com/rysana-os/ftlc/issues/345). These are reports
  against 0.4.26. Use them as regression inputs. Their status on 0.4.28 is unverified.

## Effect on the PCB tools

| Existing work at the reviewed commit | What FTLC could change |
|---|---|
| [A*](../../../src/router_search.cpp), [negotiation](../../../src/router_negotiate.cpp), [exact verification](../../../src/verify.cpp) and [analytical placement](../../../src/placer.cpp) | Generated instructions, memory use and arithmetic can change. Register allocation manages live intervals and spills. It gives no rule to route copper around obstacles, legalise a footprint or preserve electrical connectivity. |
| [Stackup and signal integrity](../../../src/board_audit.cpp), [pair inspection](../../../src/diff_pair_inspector.cpp), [PDN impedance](../../../src/pdn_impedance.cpp) and [EMC screening](../../../src/emc_audit.cpp) | Items 71, 307, 343 and 406 already cover impedance equations, inductance calibration, supply impedance and EMC checks. A compiler supplies neither a transmission-line model nor an EM field solution. Items 407 and 475 remain separate work on cavities and rule previews. |
| [PEX](../../../src/pex_extract.cpp) and [SPICE](../../../src/spice_sim.cpp) | Items 403 and 404 already extract RLC networks and solve linear circuits with modified nodal analysis. Check extracted values, waveforms and the optional local ngspice launch. FTLC cannot implement the open GPU work in 405 or supply the IBIS models in 480. |
| [Thermal and DC solver](../../../src/thermal_dc.cpp) and validation, items 45, 150, 151 and 155 | FTLC documents one byte per `vector<bool>` element. The thermal solver uses one such mask indexed by node. At 10 million nodes that mask alone takes about 10 MB against 1.25 MB if packed, before allocator overhead. Compare peak memory, residuals and temperatures as the mesh grows. This is a storage estimate. |
| [Desktop](../../../src/gui_main.cpp), Python tools and KiCad integration | FTLC has no GUI framework or KiCad bridge. It cannot replace Python, the editor or KiCad DRC. Keep the existing desktop library interfaces. |

## Licence and clean-room boundary

The [FTLC licence][licence] grants MIT rights. Local use is compatible with
[HyperRoute's AGPL-3.0-or-later licence](../../../LICENSE). The runtime exception
removes FTLC's MIT conditions on compiled programs, including embedded portions of
its runtime and library. HyperRoute still has its own source and notice obligations.
The exception does not cover distributing the compiler itself or copying source files.

Retain the copyright and permission notice on copies or substantial portions of the
MIT code. Check other files separately. The licence identifies LLVM libc and Arm math
code under Apache-2.0 with the [LLVM exception][apache]. For embedded object code
the exception waives sections 4(a), 4(b) and 4(d). Do not extend that waiver to copied
source. Check attribution, changes and corresponding source before distribution.
There is no apparent licence blocker to using the compiler. This review imports no
code, headers or benchmark data files. Keep the clean-room DSN and SES implementation
independent. Use a written behaviour test for any idea taken from the review.

## Conditions to reopen the decision

1. **Start with a small local test.** On x86-64 Linux, use the same unmodified source
   for a two-file macro and private-name test, an archive round trip and a geometry
   test. Include the rounding case above. Test both file orders, `-O0` and `-O3`.
   Stop on a wrong value, missing diagnostic, compiler crash or required source edit.
   Do not port the application to make this trial pass.
2. **Require a supported build before wider use.** Check the real CMake targets,
   Catch2 discovery, SIMD isolation, Unicode board paths, thread affinity and the
   offline tests. Require evidence for the contraction policy. Keep the existing
   coverage, sanitizer and fuzz jobs. Stop on any loss of functionality or gate.
3. **Check the output first.** Run [golden tests](../../../tests/test_golden.cpp),
   `tools/determinism.py` and `tools/ci_regression.py`. Compare Windows and Linux
   x86-64, macOS and Linux arm64 (item 317), one and multiple router threads and
   both hash salts. Check exact session bytes and SHA-256, expansions, routed counts,
   vias, verified clearance and connected copper. Require zero new violations on each
   of eight demos and 21 KRT boards with KiCad CLI and Python module 10.0.9.
   Stop on any mismatch. Keep the stored hashes and baselines.
4. **Separate build and execution costs.** Use Lee's PC and the
   [PC protocol](../../BENCHMARKS.md#pc-timing-protocol) for speed claims. Use an
   exclusive slot, ordinary pages, fixed settings, AC power and a sleep guard.
   Check the load and power plan before and after. Discard a warm-up and alternate
   the order for at least three pairs. Compare clean builds, one source edit and
   one shared-header edit through the same passed tests. Record compiler versions,
   flags, job counts, cache state, peak memory and time. First try precompiled
   headers on the supported compiler if a trace shows repeated parsing dominates.
   Avoid unity builds across files with different ISA flags.
5. **Measure routing separately** with `tools/ab_bench.py --require-identical` on
   the same DSNs and rules. Report each of the 29 boards with minimum, median,
   maximum, range and spread. Overlap leaves the timing unresolved. A clean-build
   win alone cannot justify adoption for daily edits. Stop if the edit-to-test
   advantage is unresolved or a board has a clear slowdown. For large multilayer
   boards add a separate [complex board](../../../bench/corpus/complex/README.md)
   screen. Record grid cells, nets, layers, matrix size, peak memory, failures
   and numerical agreement. Compiler build cost scales with the source program.
   Board size changes the work and data of the executable.

[version]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/version.h
[build]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/build.md
[targets]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/targets.md
[driver]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/main.cpp
[options]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/command-line.md
[preprocess]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/front/preprocess.cpp#L4343-L4366
[ir]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/ir/ir.h
[passes]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/ir/pipeline.cpp
[vector]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/ir/vectorize.cpp
[workers]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/support/parallel.h
[alloc]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/backend/regalloc.cpp
[cache]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/cache.cpp
[diff]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/differences.md
[objects]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/main.cpp#L2197-L2257
[libs]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/main.cpp#L3778-L3795
[windows]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/targets/x64-windows.md
[runtime]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/main.cpp#L1861-L1872
[mac]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/targets/a64-macos.md
[flags]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/main.cpp#L785-L805
[handler]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/src/driver/main.cpp#L1050-L1065
[licence]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/LICENSE
[apache]: https://github.com/rysana-os/ftlc/blob/17864652475cad8da4daf2b5b71571fd75eecd27/docs/apache-2.0.txt
[j1]: https://github.com/lemire/Code-used-on-Daniel-Lemire-s-blog/blob/b0db0d4b54f0328b0502e6031193a9e548cf7182/2026/12/ftlc/results_big4_compile_j1.tsv
[bench]: https://github.com/lemire/Code-used-on-Daniel-Lemire-s-blog/blob/b0db0d4b54f0328b0502e6031193a9e548cf7182/2026/12/ftlc/driver.py
[logs]: https://github.com/lemire/Code-used-on-Daniel-Lemire-s-blog/tree/b0db0d4b54f0328b0502e6031193a9e548cf7182/2026/12/ftlc/results
