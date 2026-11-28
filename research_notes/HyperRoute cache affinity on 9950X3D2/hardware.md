# Cache topology and core handoff measurements

## What does 192 MB mean on this part?

### Takeaway

The AMD Ryzen 9 9950X3D2 Dual Edition has two 8-core core complex dies (CCDs). Each group of eight physical cores (16 logical processors with SMT) shares a 96 MB L3 cache. A worker staying on one CCD has that local pool. Coherent accesses can reach data on the other die through the I/O die. [AMD specifications](https://www.amd.com/en/products/processors/desktops/ryzen/9000-series/amd-ryzen-9-9950x3d2-dual-edition.html) · [AMD Zen 5 Software Optimization Guide §2, L2 and L3 caches](https://docs.amd.com/api/khub/documents/RCLISlZoOyWkKA9SYwLLDQ/content) · [The Register, exact-part review and interconnect description](https://www.theregister.com/systems/2026/04/21/amds-ryzen-9-9950x3d2-dual-edition-tested/5226450)

### Cited Findings

- AMD lists 16 cores, 32 hardware threads, 16 MB L2 and 192 MB L3. Its launch figure of 208 MB adds L2 and L3. Each CCD has 32 MB of native L3 plus a 64 MB SRAM cache die below it. The previous 9950X3D has one 96 MB pool and one 32 MB pool. [AMD specification](https://www.amd.com/en/products/processors/desktops/ryzen/9000-series/amd-ryzen-9-9950x3d2-dual-edition.html) · [AMD launch](https://www.amd.com/en/newsroom/press-releases/2026-4-22-amd-launches-ryzen-9-9950x3d2-dual-edition-processor.html) · [AMD cache stack diagram](https://www.amd.com/en/products/processors/technologies/3d-v-cache.html) · [Tom’s Hardware, exact-part review](https://www.tomshardware.com/pc-components/cpus/amd-ryzen-9-9950x3d2-review)
- AMD's Zen 5 guide describes a private 1 MB L2 per physical core, an L3 shared by cores in a complex and 64-byte data-cache lines. L2 evictions can supply the L3. A local miss can trigger a local peer-L2 transfer. The Register identifies the I/O die as the link between the desktop CCDs and the site of the shared memory controller. A remote-cache transfer and a DRAM read have different data sources. [AMD Zen 5 Software Optimization Guide, §2](https://docs.amd.com/api/khub/documents/RCLISlZoOyWkKA9SYwLLDQ/content) · [The Register](https://www.theregister.com/systems/2026/04/21/amds-ryzen-9-9950x3d2-dual-edition-tested/5226450)
- On this SKU, an independent Windows review describes core parking for recognized games/runtimes. Phoronix confirmed with AMD that the Linux cache-versus-frequency preference has no effect on this symmetric part. Neither source establishes where Windows schedules this router. [The Register, core parking](https://www.theregister.com/systems/2026/04/21/amds-ryzen-9-9950x3d2-dual-edition-tested/5226450) · [Phoronix, including AMD confirmation for Linux](https://www.phoronix.com/review/amd-ryzen-9950x3d2-linux)

### Inferences

- Two groups of workers with independent working sets can use capacity on both CCDs and all 16 cores. If they scan the same read-only data, local copies can occupy both caches. A new write after another core has read or changed the line can require coherence work. A thread that migrates can lose local access to its hot data. The move does not copy an entire cache or data structure. [AMD Zen 5 guide](https://docs.amd.com/api/khub/documents/RCLISlZoOyWkKA9SYwLLDQ/content) · [Cache coherence state overview](https://developer.arm.com/documentation/den0013/latest/Multi-core-processors/Cache-coherency/MESI-and-MOESI-protocols)

### Gaps

- The cited public documents do not provide an exact per-state cost or cache-to-cache/DRAM sourcing policy for every read and write on this SKU. Do not equate a missing cache line, thread migration, or crossing a capacity threshold with a transfer of known duration. [AMD Zen 5 guide](https://docs.amd.com/api/khub/documents/RCLISlZoOyWkKA9SYwLLDQ/content)

## How large is the measured cross-CCD handoff cost?

### Takeaway

PC Games Hardware reports **about 20–23 ns within a CCD and 84–86 ns between CCDs** on core-to-core pair matrices for the 9950X3D2 and 9950X3D. These are the author's typical ranges after averaging, shared across the two matrices in the article's description. They supply an order of magnitude for that test on the review system. [PC Games Hardware, “20.000 Latenz-Messungen,” 21 April 2026](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923)

### Cited Findings

- The reviewer ran MicroBenchX ten times per processor, removed outliers, then averaged. The two matrices separate into two clear domains. The local figures describe typical inter-core pairs, rather than extrema encompassing an SMT sibling, self-pair or every matrix cell. The author reports some differences between the CCDs and CPUs. [Original test and heat maps](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923)
- The published MicroBenchX implementation pins two threads, measures their elapsed time and divides by twice the iterations. Its default mode alternates atomic compare-exchange on a shared word. The per-handoff figure represents roughly half a back-and-forth. Its optional “owned” mode places the threads’ writes on different lines. PCGH gives the tool name but does not specify mode, exact source revision, or an outlier cutoff in the method text. [Source, timer and divisor](https://github.com/CXWorld/MicroBenchX/blob/main/source/MicroBenchX.Icl/CoherencyLatency.cpp#L201-L219) · [Source, test implementation](https://github.com/CXWorld/MicroBenchX/blob/main/source/MicroBenchX.Icl/CoherencyLatency.cpp#L235-L309) · [PCGH original method](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923)
- A second original article from Impress measured this SKU with core-to-core-latency-plus and supplies heat maps. Its protocol used 5,000 iterations per pair and 300 pair samples per set over 30 sets. It is corroborating exact-SKU evidence from a different test. The text extraction did not establish a comparable second set of numeric ranges. [Impress review and heat maps](https://akiba-pc.watch.impress.co.jp/docs/parts_review/cpu_benchmark/2104109.html)

### Inferences

- A repeatedly written shared counter, queue index or cache line is a candidate for costs of this kind. Two unrelated variables within the same 64-byte line can force transfers when different cores write to them. Threads that stay on separate CCDs can share a line repeatedly even if neither thread migrates. Per-worker private state and clean, already-cached read-only data behave differently. [AMD uProf, cache-line and offset reporting](https://docs.amd.com/r/en-US/57368-uProf-user-guide/Cache-Analysis-Using-CLI) · [AMD guide](https://docs.amd.com/api/khub/documents/RCLISlZoOyWkKA9SYwLLDQ/content) · [MicroBenchX code](https://github.com/CXWorld/MicroBenchX/blob/main/source/MicroBenchX.Icl/CoherencyLatency.cpp)
- A 4 + 4 worker test can outperform eight workers sharing one CCD when separate working sets benefit from the second L3 or the work disperses heat. It can lose when workers exchange hot writable data. Benchmark without confounding different physical core counts. [PCGH](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923) · [The Register, power and workload measurements](https://www.theregister.com/systems/2026/04/21/amds-ryzen-9-9950x3d2-dual-edition-tested/5226450)

### Gaps

- Neither review measured HyperRoute or this particular PC. PCGH’s pair test supplies no value for ordinary L3 load latency, bandwidth, migration cost, DRAM latency, number of handoffs in HyperRoute, or routing time saved. [PCGH](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923)

## Does a second CCD always hurt?

### Takeaway

Outcomes depend on the workload. Windows scheduling tests on the exact part show both gains and losses. Production workload comparisons between two CPU models have further differences in power and boost. [Chimolog, purchased 9950X3D2 on Windows](https://chimolog.co/ryzen-9-9950x3d2) · [The Register, exact-SKU review](https://www.theregister.com/systems/2026/04/21/amds-ryzen-9-9950x3d2-dual-edition-tested/5226450)

### Cited Findings

- On one system, Chimolog reports that turning Windows Game Mode off raised Escape from Tarkov's mean frame rate by around 20%, left another game little changed and reduced Zenless Zone Zero performance. Game Mode changes placement and other behavior. These cases demonstrate work dependence and cannot isolate a per-CCD handoff cost for this router. [Chimolog, game sections](https://chimolog.co/ryzen-9-9950x3d2)
- The Register saw 3–9% production workload gains compared with the 9950X3D with one stacked cache tile. The two parts differ in TDP and boost as well as cache. This is a comparison across CPU models, not a matched affinity experiment. [The Register](https://www.theregister.com/systems/2026/04/21/amds-ryzen-9-9950x3d2-dual-edition-tested/5226450) · [AMD’s own 9950X3D2 specifications](https://www.amd.com/en/products/processors/desktops/ryzen/9000-series/amd-ryzen-9-9950x3d2-dual-edition.html)

### Inferences

- Preserve both hypotheses. Stable per-CCD ownership can help frequently communicating workers. Additional independent work can exploit both CCDs. An equal-core test, verified placement, phase measurements, and the real board suite distinguish the two on HyperRoute. [AMD cache architecture](https://docs.amd.com/api/khub/documents/RCLISlZoOyWkKA9SYwLLDQ/content) · [PCGH handoff results](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923)

### Gaps

- Research provenance, 27 November 2026. Parallel Deep Research completed response `resp_cc579e5f-ffbe-4026-a48d-f67831ff40d1`. Requested effort was high. The service returned `effort_used=medium`. Its broad synthesis missed both exact-SKU pair tests. Targeted Parallel Search and Fetch located and checked PCGH, Impress, the benchmark source, and AMD documents. The broad synthesis alone would have led to an incorrect claim that no published matrix exists. [PCGH original](https://www.pcgameshardware.de/Ryzen-9-9950X3D2-CPU-284268/Tests/3D-V-Dual-Cache-Vergleich-Benchmarks-kaufen-1525923) · [Impress original](https://akiba-pc.watch.impress.co.jp/docs/parts_review/cpu_benchmark/2104109.html)
