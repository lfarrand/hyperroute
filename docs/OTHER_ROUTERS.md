# Comparing with other autorouters

`tools/bench.py` runs any number of routers on the same boards, under the same time cap, and
scores them all the same way. Each board is stripped of tracks, vias and pours, routed,
brought back into KiCad and judged by KiCad:

- **routed**: the stripped board's unrouted connections minus those left on the routed
  board, both counted by KiCad's connectivity (pcbnew).
- **new DRC violations**: `kicad-cli pcb drc` violations on the routed board that the
  stripped board didn't have, matched by identity, using the project's own `.kicad_pro` and
  `.kicad_dru` rules. A router that routes more but breaks DRC hasn't won.
- **time**: wall-clock time of the router process alone (JVM or Python start-up included,
  KiCad export, import and DRC excluded).
- **vias** and **track (mm)**: counted on the routed board.

## Published comparison on 31 December 2026

[Run 369](https://github.com/lfarrand/hyperroute/actions/runs/50852922166)
used HyperRoute `2cbd4fd4`. The [archived table](https://github.com/lfarrand/hyperroute/blob/ec9e9e96c2420deafe06baaff888d4b85dd76aa5/README.md)
gives the exact versions, timeouts, vias and track counts. The [live
comparison](https://github.com/lfarrand/hyperroute/blob/benchmark-results/README.md)
moves when the next publication succeeds.

![Archived comparison of eight routers on the demo and KRT suites, run 369](https://github.com/lfarrand/hyperroute/blob/ec9e9e96c2420deafe06baaff888d4b85dd76aa5/summary.svg?raw=true)

| Router | Demos scored | Connected / 2,835 | New DRC | KRT scored | Connected / 4,688 | New DRC |
|---|---:|---:|---:|---:|---:|---:|
| HyperRoute | 8/8 | 2,805 | 0 | 21/21 | 3,940 | 0 |
| Freerouting | 5/8 | 683 | 39 | 13/21 | 1,062 | 33 |
| fastroute | 2/8 | 179 | 31 | 13/21 | 1,242 | 623 |
| AutoRoute | 8/8 | 2,473 | 978 | 20/21 | 2,585 | 2,031 |
| KiCad Routing Tools | 7/8 | 1,377 | 2,579 | 21/21 | 4,674 | 10,182 |
| pcb-routing | 6/8 | 843 | 0 | 17/21 | 1,645 | 9 |
| tscircuit | 8/8 | 991 | 1,753 | 18/21 | 1,391 | 4,323 |
| TraceMaker | 5/8 | 679 | 0 | 14/21 | 1,577 | 0 |

An unscored board contributes no connections or DRC count. A timeout can
still score if the router saved a usable result. HyperRoute finished five
demos and ten KRT boards with all connections and no new errors. KiCad
Routing Tools connected more on KRT but added 10,182 errors. Other adapters,
including Kelvin and KouRoute, have separate records below. They did not
participate in this published run.

The [StudyPC default pass](BENCHMARKS.md#studypc-on-31-december-2026)
used `42e19c128` and connected 3,924 on KRT. The two results have different
revisions and run conditions. The Actions jobs run on separate shared
machines. Do not compare their seconds with one another or with StudyPC.
See [benchmark history](BENCHMARK_HISTORY.md) for earlier versions.

## PCBench and the 29 development boards (item 289)

On December 26, 2026, KiCad 10.0.9 checked HyperRoute `6bd19235` and Freerouting 2.6.0.
The [record](../bench/sweeps/2026-12-26_item289-pcbench/README.md) gives each board, the source terms, the commands, and the four DSN name differences.

| Set | Router | Boards | Complete | Clean | Complete and clean | Complete with zero errors | Timeouts |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| KiCad demos | HyperRoute | 8 | 5 | 8 | 5 | 4 | 0 |
| KiCad demos | Freerouting | 8 | 5 | 3 | 3 | 2 | 3 |
| KRT | HyperRoute | 21 | 9 | 21 | 9 | 5 | 0 |
| KRT | Freerouting | 21 | 10 | 8 | 7 | 5 | 10 |
| PCBench | HyperRoute | 1,182 | 902 | 1,053 | 848 | 331 | 45 |
| PCBench | Freerouting | 1,182 | 856 | 624 | 614 | 277 | 292 |

A complete board has at least one eligible connection and no open connection between pads on the board.
A clean board has no new DRC error and no cut error list. A pass requires both conditions.
The zero-error column requires a complete board without any error, even an error present before routing. Timeouts cannot pass.

PC in use. The PC had an AMD Ryzen 9 9950X3D2 with 16 cores and 32 logical processors.
The test used WSL, two threads per board, and one attempt per router.
The router limit was 600 s per development board and 60 s per PCBench board.
The original batch used up to eight development boards or twelve PCBench boards at a time.
The JVM used two active processors and a 3 GiB heap limit. These counts give no speed comparison.

The original parallel run did not follow the one-router rule. The shared workload can affect the timeout counts.
Use one router process at a time for a repeat. A serial run can give different counts.

The PCBench archive has 1,182 design directories. Neither router ran on the eight held-out designs.
The totals include these eight entries. Each router attempted 1,174 boards.
KiCad found new errors on 69 of 1,126 scored HyperRoute boards and 257 of 882 scored Freerouting boards.
Timeout sessions added four and one, respectively.
Across all sessions with a DRC result, the totals were 73 of 1,170 for HyperRoute and 258 of 883 for Freerouting.

The test removes pours. The Freerouting result for 1,142 boards with planes uses a different set and procedure.
The adapter accepts a Freerouting jar for PCBench only. Run it with the Python interpreter of KiCad 10.0.9.

## External suites (item 133)

These suites are separate from the 29 regression boards. Each row uses one attempt per board.
A dash means no complete measurement. Each suite is at a pinned commit, with KiCad 10.0.9 as the judge.

| Suite and test set | Boards | Router cap | Suite pass | Fully connected with no new violation by identity |
|---|---:|---:|---:|---:|
| [Koppar](https://github.com/Koppar-AI/autorouter-bench/tree/ac4b16dadfe6750e19af892acbb10242c1d2c8e9) placement | 8 | 1,200 s | 3/8 | 3/8 |
| Koppar zap25 placement | 25 | 1,200 s | - | - |
| [pcb-corpus](https://github.com/punkfab/pcb-corpus/tree/1e999b4eefd5fdfcc90dc376d2882390245a8e0d) full manifest | 235 | 600 s | 14/235 | 23/235 |
| [PCBWorld](https://github.com/LGAI-Research/PCBWorld/tree/b3d62f5c37e7528670d112e03d9a90029f23f4f3) D3 test | 119 | 1,200 s (local) | 105/119 | 109/119 |
| D3 easy / medium / hard | 99 / 10 / 10 | 1,200 s (local) | 90 / 8 / 7 | 94 / 8 / 7 |

**23 December 2026.** The [record](../bench/sweeps/2026-12-23_item133-external-suites/README.md) has each board, each cause, the replay commands and the licences.
The router was built from commit `fcb12b54`. The PC was in use, so there is no speed claim.

- Failed, refused and rejected boards stay in the totals. D3 has four without a score: three held-out boards and one that the suite's script rejects.
- On `pcb-corpus`, 7,660 of 37,694 connections on the board are open. 6,437 connections are on nets that the harness gives to a copper pour.
  After the refill, these pours have separate parts. [Item 237](PLAN.md#237-bridge-power-pour-islands-and-connect-the-pour-nets) owns them.
- On six `pcb-corpus` boards, HyperRoute did not find the main outline, so it routed nothing. They count as failures.
- One corpus board stopped at the limit. It needs a repeat on a free PC.
- D3 has no new error. Our rule does not count a pad outside the board outline. The suites do, and this makes the difference of four D3 boards.

The [first Koppar run](../bench/sweeps/2026-12-21_item133-external-bench/README.md) of 21 December gave 1/8 on an older commit.

- Koppar removes pours. It counts the increase in each error type from the human board.
  A pass needs all connections and no increase in any type. The MIT licence covers the code only.
  Each manifest gives the source and licence for each board.
- pcb-corpus keeps pours. Use the timeout from its baseline script. The 30 s TraceMaker example
  has a separate router budget. Each board keeps its source licence. See its SOURCE.json and licence file.
- PCBWorld has 679 source boards. The split file lists 678 eligible boards and 119 test boards.
  Use the test lists as written. The public protocol does not set a common router time limit.
  The benchmark code uses BSD-3-Clause. The separate GPLv3 engine stays out of process.
  Check each PCBench design's terms before use. No permission to redistribute boards is implied.
- For pcb-corpus and PCBWorld, a clean pass needs all connections and zero error-level violations.
  For HyperRoute, compare error identities with the stripped board. Count repeated identities separately.
  A new error can replace an old error of the same type. The identity check detects that change.

### Run a set

Use a new scratch directory outside the repository for each set. Check the source terms first.
The adapter downloads source archives by commit. For Koppar and D3, it runs the pinned
preparation scripts in that directory. Koppar checks its board downloads against its checksums.
D3 uses [PCBench](https://github.com/PCBench/PCBench/tree/dec3be75cbdef74787625f9043c7391cd473bb64)
and the two KiCad 10 patches from Koppar. The adapter selects all three D3 test lists.
It puts the refill helper in the scratch tree. It does not load the GPL engine or a model.

Use KiCad 10.0.9 on PATH. In PowerShell, set `$router` to the executable and `$py` to the KiCad Python interpreter.
Set `$scratch` to a directory outside the repository. Use a new subdirectory for each replay.
Run one command at a time in the assigned router slot.

```powershell
& $py -I tools/external_bench.py koppar --scratch "$scratch/k8" --router $router --kicad-python $py
& $py -I tools/external_bench.py zap25 --scratch "$scratch/k25" --router $router --kicad-python $py
& $py -I tools/external_bench.py pcb-corpus --scratch "$scratch/corpus" --router $router
& $py -I tools/external_bench.py pcbworld --scratch "$scratch/d3" --router $router --kicad-python $py --cap 1200
```

The default is 16 threads for each board. Change this with `--threads`. `--jobs` routes more than one board at a time.
Use `--prepare-only` to download and prepare the boards without a route. `--part-minutes N` starts no new board after `N` minutes.
Then continue with the same command and `--resume`. The adapter refuses to continue with a different router, adapter or limit.
It refuses the held-out boards of [item 134](BENCHMARKS.md) and keeps them in the total.

The D3 example uses a local 1,200 s limit. Each limit covers the router process only.
The pcb-corpus reference script limits its entire tool command. Do not compare times.
PCBench uses the KiCad Python module for DSN export and session import. The other sets use the SWIG-free harness.
The adapter applies the project rules. When it keeps pours, it leaves the pour nets to the pours.
Koppar and D3 use KiCad Python in separate processes for preparation and scoring.

| Set | Connection score | DRC score |
|---|---|---|
| Koppar and zap25 | Percentage of the stripped ratsnest removed, all pads | Sum of positive error count changes by type after refill |
| pcb-corpus | Fraction closed, with a lower bound of zero. Count the supplied unfilled input and the refilled output | Total errors. Use `clean_reference` to select the 77 clean designs |
| PCBWorld D3 | On each net count connected groups that contain pads. Divide the total decrease by the initial number of groups minus the number of nets | Total errors for clean pass. Exclude the warnings used in the training reward |
| PCBench | Connections between pads on the board | All errors after import, without a refill |
| HyperRoute | Connections between on-board pads only | New error identities, by type and item UUID or description |

D3 uses one deterministic attempt. KiCad 10.0.9 differs from PCBWorld's KiCad 9.0.8.
Treat the result as a local check of the clean-pass rule. It cannot reproduce the paper's
checker or its potential reward. KiCad truncates DRC lists at 199 errors per type and 499
unconnected items. The adapter records truncated DRC reports in `drc_truncated`. A truncated
violation check or a timed-out run cannot record a pass. A board without a connection
inside its outline cannot record a pass under the HyperRoute rule.

The adapter checks board names in all five sets and rejects case collisions or
duplicate PCBWorld design names before preparation. It hashes staged inputs and stripped
boards to detect exact duplicates within a suite. Exact duplicates stay in `rows`, but
`totals` excludes them from `unique_boards`, `suite_pass` and `identity_pass`. The adapter
also compares each board against the 29 development boards (eight KiCad demos and 21 KRT
boards) by file hash, source repository and board name. `totals` reports both unique passes
and disjoint passes that exclude development-board overlap.

The adapter writes `row.json` after each board and `partial.json` at the end of a part.
It writes `results.json` only when the row count equals the expected suite count, and refuses
to overwrite an existing `results.json`. Keep failures in the denominator. An exit code
of 1 indicates unscored boards or a truncated run. Check the errors and keep the numbered
scratch folders for diagnosis. A partial file does not qualify as a run.
Copy only the final JSON and a run note into a new directory under `bench/sweeps/`.
Record the HyperRoute commit, replay command, limits, checker versions and item 127 causes.
Keep the boards, licences and working files together outside the repository.

## The alternatives

| router | licence | how it runs | input / output | benchmarked |
|---|---|---|---|---|
| [Freerouting](https://github.com/freerouting/freerouting) | GPL-3.0 | Java jar (2.5 and later need Java 25), headless CLI | DSN → SES | yes |
| [fastroute](https://github.com/parisxmas/fastroute) | GPL-3.0 | Rust port of Freerouting, CLI | DSN → SES | yes |
| [AutoRoute](https://github.com/pingpongshow/AutoRoute) | MIT | Rust negotiated-congestion router, CLI | DSN → SES | yes |
| [KiCad Routing Tools](https://github.com/drandyhaas/KiCadRoutingTools) (KRT) | MIT | Python with a Rust A* core | `.kicad_pcb` → `.kicad_pcb` | yes |
| [pcb-routing](https://github.com/9thAxis/pcb-routing) | MIT or Apache-2.0 | Rust negotiated-congestion grid router, driven by its Python KiCad bridge | `.kicad_pcb` → `.kicad_pcb` | yes |
| [tscircuit autorouter](https://github.com/tscircuit/tscircuit-autorouter) (`@tscircuit/capacity-autorouter`) | MIT | JavaScript library, a pipeline of solvers over hypergraphs; reads its own SimpleRouteJson | DSN → SES through this repository's bridge (`tools/tscircuit_bridge.py`) | yes, from npm |
| [TraceMaker](https://github.com/DingoOz/TraceMaker) | GPL-3.0 | C++20 lattice router with rip-up chains, a relaxed-clearance rescue and optional CUDA/Metal cost fields; built here for the processor only | `.kicad_pcb` → `.kicad_pcb` | yes, since 2026-11-29 |
| [gpuroute](https://github.com/mikehoyer/gpuroute) | MIT | PathFinder router with C++, CUDA, and ROCm HIP cores and a Python KiCad JSON exporter and importer | `.kicad_pcb` → `.kicad_pcb` | yes, since 2026-12-20 |
| [Topola](https://codeberg.org/topola/topola) | MIT | Rust topological (rubberband) router (`topola-cli`), headless CLI; official mirror at [GitHub](https://github.com/mikwielgus/topola) | DSN → SES | yes, since 2026-12-25 |
| [GridLess](https://github.com/bat654321/GridLess) | MIT | Rust gridless topological autorouter (`gridless-cli`) for KiCad 10 | `.kicad_pcb` → `.kicad_pcb` | yes, since 2026-12-25 |
| [KouRoute](https://github.com/kouhei1970/KouRoute) | MIT | Python, NumPy and C99, headless A* and PathFinder with KiCad CLI checks | `.kicad_pcb` → `.kicad_pcb` | [48 public inputs](../bench/sweeps/2026-12-28_item547-kouroute/README.md), workflow withheld |
| [Kelvin](https://github.com/hridaya423/kelvin) | GPL-3.0-or-later | Rust autorouter for KiCad 10. The adapter uses private copies and blocks network access. | `.kicad_pcb` → `.kicad_pcb` | yes, since 2026-12-27 |
| [route-rnd](http://www.repo.hu/projects/route-rnd/) | GPL | pcb-rnd's external router, tEDAx | via pcb-rnd | no: see below |
| [OrthoRoute](https://github.com/bbenchoff/OrthoRoute) | MIT | GPU PathFinder (CUDA or Metal; `--cpu-only` exists) | `.ORP` → `.ORS` via a KiCad IPC plugin | no: see below |
| [metalrouter](https://github.com/melihkarakelle/metalrouter) | MIT | Apple Metal GPU grid PathFinder (macOS / Apple Silicon, 2–8 layers), CLI | DSN → SES | no: see below |
| [Sprocket](https://github.com/spikonado/sprocket) | FSL-1.1 (Apache-2.0 future) | AI hardware agent with desktop, CLI and server modes; writes KiCad 10.99 (`20261031`) boards | agent session | no: see below |
| [Backplane](https://github.com/BackplaneWorks/Backplane) | MIT core, GPL-3.0-or-later engines, separate library terms | Rust hub, GPUI desktop, `bp-placement`, `kroute`, SketchRoute and openEMS | agent session and IPC | no |
| [Cathode](https://cathode.ai) | commercial (GPL-3.0 KiCad 10.99 component) | desktop app (macOS, Windows, Linux beta) connected to hosted `Cathode Pro` / `Lite` models; no headless CLI | `.kicad_sch` + `.kicad_pcb` (`20261031` → `20260206` via `kicad-cli pcb downgrade`) | no: see below |
| [Placemate](https://placemate.io/) | proprietary | KiCad 10 or Altium | board → offline HTML assembly guide | no routing result |
| [DeepPCB](https://deeppcb.ai) | commercial | cloud service, KiCad plugin | uploads the board | no: needs an account |
| [Quilter](https://www.quilter.ai) | commercial | cloud service | uploads the board | no: needs an account |
| TopoR, Allegro/Specctra, Altium | commercial | desktop, mostly Windows | own formats or DSN | no: licences |

Not benchmarked here:

- **KouRoute** (27 December 2026). The [MIT source at commit
  `10170372f1c07a463fe13bb1a7ac945bcac44322`](https://github.com/kouhei1970/KouRoute/tree/10170372f1c07a463fe13bb1a7ac945bcac44322)
  identifies itself as 0.2.0. There was no tag or published release. Python and NumPy read the board
  and project. A C99 program negotiates paths on a grid. KiCad 10 refills the zones and checks the
  board. The driver removes affected new copper and tries again. Placement is a separate command.
  The [Windows checks](research/kouroute-2026-12-27/NOTES.md) closed both upstream demos. One
  upstream test failed because it expected conflicts on the first pass. The published six-layer
  comparison permitted vias in pads. KouRoute used 410 of them in its uniform-width run.
  [Plan item 547](PLAN.md#547-compare-kouroute-on-the-public-boards-with-kicad-as-the-referee)
  uses [the native board adapter](../tools/kouroute_bench.py). The
  [28 to 29 December comparison](../bench/sweeps/2026-12-28_item547-kouroute/README.md)
  used KouRoute 0.6.0 and KiCad 10.0.9 on the 8 demos, 21 KRT inputs and 19 complex boards.
  Exit 1 can leave a usable partial board. Exit 0 can leave errors or changed objects.
  The workflow waits for PC qualification. CI runs the referee tests only.

- **Sprocket** (reviewed 2026-12-20 from
  [`mgwalkerjr95/ai-pcb-layout-boards`](https://github.com/mgwalkerjr95/ai-pcb-layout-boards) and 2026-12-26 in
  [sprocket-2026-12-26/NOTES.md](research/sprocket-2026-12-26/NOTES.md)): agent-driven hardware workspace that drives
  external `KiCadRoutingTools` for PCB routing and exported KiCad 10.99 (`(version 20261031)`) files requiring
  `kicad-cli pcb downgrade` before KiCad 10.0.9 checks.
- **Backplane** ([source review of 29 December 2026](research/backplane-2026-12-29/NOTES.md)).
  At `6db0f2fb6b` the Rust hub and GPUI manifests specify `0.17.4`. The latest stable release remains `v0.17.3`.

  The desktop build includes the experimental Blood editor by default. New installations still select the regular KiCad fork (`bp.17.3`).
  Blood `bp.18.2` (`e668ecac7a`) requires a separate selection. Both engines use GPL-3.0-or-later.

  The MIT license covers original Backplane code. The [component notices](https://github.com/BackplaneWorks/Backplane/tree/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/deploy/licenses) give separate terms.

  The hub uses a CPU grid router and the KiCad IPC interface. The fork also offers SketchRoute.
  The CPU and OpenCL field solver does electromagnetic simulation. We found no comparable standalone KiCad 10.0.9 batch routing result.

  The new KiCad 10 export reports losses before it writes a copy. Check the copy with stock KiCad.
  The hub sends usage data unless the user disables it. HyperRoute excludes telemetry.
  Phase BJ covers items 506 to 517. Phase BV adds items 595 to 597, and Phase BW item 614 incorporates stacked multi-board connector checks.
- **Cathode** ([`cathode.ai`](https://cathode.ai), Cathode Labs, Inc.; reviewed 2026-12-20, see
  [`docs/research/cathode-2026-12-20/NOTES.md`](research/cathode-2026-12-20/NOTES.md)): commercial
  desktop schematic and PCB editor (`0.1.1185` tested in `ai-pcb-layout-boards`; live installer
  `0.1.1577` observed 2026-12-20 for Windows x64 and macOS arm64, plus a Linux x64 AppImage). It
  embeds a modified KiCad 10.99 desktop component (corresponding source offered under GPL-3.0-or-later
  at `https://cathode.ai/api/desktop-source`) and sends AI agent requests through its hosted gateway
  (`Hobby` `$24/month`, `Pro` `$100/month`, `Teams & Enterprise` custom; no headless batch CLI). Under
  its consumer terms (`2026-11-18`), hosted chats and opened project files may be retained for
  evaluation and model training without a fixed expiration. On `ai-pcb-layout-boards` (`0` DRC and
  `0` opens on both runs after `kicad-cli pcb downgrade` from `20261031` to `20260206`), `Cathode Pro`
  finished `buck` in `7.7 min` (`$2.39` reported Pro credit estimate, `85` segments, `29` vias with
  `0` vias on `/SW`, `5` priority-nested and multilayer zones; switching-loop inductance and `5 A`
  temperature rise were not simulated) and `iox32` in `11.7 min` (`$3.75`, `449` segments, `35` vias,
  `2` ground zones, `954.4 mm` track length — the longest of the ten runs, trading wirelength for 32
  collinear channel-ordered LEDs). Clean-room deterministic capabilities inspired by those artifacts
  are tracked in Phase Z (plan items 192 to 198).
- **Placemate** (Fermium GmbH, [checked on 2026-12-21](research/placemate-2026-12-21/NOTES.md))
  guides manual assembly of a finished board. Version `1.0.0` supports KiCad 10.0 or later on Windows, macOS and Linux.
  Altium Designer 26, Altium Develop and the CLI require Windows.
  The guide shows parts, pin marks and assembly progress in one offline HTML file.
  The [terms](https://placemate.io/terms/) give one person a perpetual USD 25 license for both editors.

  Readers need no license. Fermium states that the full product needs no server.
  The [trial](https://placemate.io/privacy/) needs a key.
  The EuroC and Cynthion demos give no routing result. We exclude Placemate from the router benchmark.
  Phase AA covers independent assembly checks in items 199 to 201.
- **route-rnd**: the Ubuntu packages (pcb-rnd 3.1.4, route-rnd 0.9.2) can't read KiCad 10
  boards ("unexpected layout version number"). pcb-rnd's DSN import loads the board with
  broken padstacks, and route-rnd then routes nothing.
- **OrthoRoute**: it reads a `.ORP` file that only its plugin inside a running KiCad 10
  GUI (IPC API) can export, and its author describes it as a router for large, regular
  backplanes and BGA escapes, not a general-purpose one.
- **metalrouter** ([`melihkarakelle/metalrouter`](https://github.com/melihkarakelle/metalrouter),
  MIT): Apple Metal GPU grid PathFinder (`DSN → SES`, 2–8 layers) requiring macOS / Apple Silicon,
  so it cannot run on Linux CI or Lee's Windows PC. Uses non-deterministic multi-try `--tries N`
  runs (`44–59 s`/try on a 272-connection 4-layer board on Apple M4), 3-level hierarchical shared
  plane-via fanout (`--plane-share`), and post-negotiation soft via renegotiation (`2.5×` / `1.6×`
  via cost). Clean-room ideas audited on 2026-12-15 feed into plan items 17/68 (`--plane-share`),
  79 (segmented `(min,+)` horizontal prefix scan adapted to Zen 5 AVX-512), and 87 (`2.5×`/`1.6×`
  soft via renegotiation).
- **Cloud and commercial routers**: they need an account or a licence. Uploading boards to a
  cloud service is a choice for the board's owner.
- **TopoR** (Eremex; commercial, Windows) was read, not run, on 2026-11-23: how it works, its
  features against HyperRoute's and the gaps are in [TOPOR_COMPARISON.md](TOPOR_COMPARISON.md).
  It is a topological router: it fixes each wire's path between obstacles first and computes
  any-angle geometry with arcs afterwards. It reads a KiCad DSN and writes a session, so it
  could be scored here; that page says what running it would need. Every figure of its speed
  and quality found is the vendor's.

## USB-C hub comparison on December 22, 2026

The [new study](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/RESULTS.md)
adds one Claude Opus 5.6 run at high effort in KiCad 10.0.8.
The author reports that Opus abandoned Freerouting and used its own Python router.
The earlier Astra 6.3 run at high effort used its own C++ router.
Each model designed its own circuit from the same prompt.

| Upstream design | Footprints | Board vias | Via traversals on 20 fast paths | Worst planar mismatch | Gerber opens / shorts | Failed geometry categories |
|---|---:|---:|---:|---:|---:|---:|
| Opus 5.6 | 329 | 1,394 | 24 | 0.166 mm | 0 / 0 | 2 |
| Astra 6.3 | 305 | 841 | 48 | 0.561 mm | 0 / 0 | 2 |

The [source checks](research/ai-pcb-layout-boards-2026-12-22/NOTES.md) cover the saved copper and the published results.
The author reports one run per design and no hardware tests.
These results give no comparison of router speed. Item 184 keeps the original 23 layouts.

## Running the comparison

**On every build of `main`** (since 2026-11-22) the `benchmark` workflow
(`.github/workflows/benchmark.yml`) runs the two commands below on GitHub runners, one job per
router side by side, and a last job joins their results (`tools/bench.py --merge`) into one
table in its log and on the run's summary page (Actions, benchmark, the run). It gates nothing
and files nothing in `bench/history/`. Each router has a runner of its own, so the times rank
the routers roughly; they are not the PC's. The jobs run other projects' newest code beside a checkout of this
repository: their token can only read it and is not left on disk, and that they can read the
source while they run is accepted (Lee, 2026-11-22). It can also be started by hand (Run workflow).

Each merge to `main` queues a comparison. The table job runs `tools/benchmark_graph.py` on
the two merged JSON files from that run. The `autorouter-comparison` artifact contains
`summary.svg` and a table with the router versions, track counts and vias. Only a push to
`main` can publish these two files to the `benchmark-results` branch. The publisher runs in
a separate job without a source checkout. An older rerun cannot replace a newer result.

The graph shows the revision that was tested. It stays at the previous result while a run
is pending or if the comparison cannot be built. Each suite needs a HyperRoute score for
every board and at least one competitor score. A missing result earns no connections.
Read the number of scored boards with the DRC count. The graph sums the recorded times
of **all attempts**, including failures and timeouts. A dash indicates a missing time.
The detailed workflow table sums only the times of scored boards.

What you need (Node and npm as well, for tscircuit; for TraceMaker CMake 3.28+, Ninja, GCC 13+ or Clang and the libraries its README lists, on Linux or macOS only; for gpuroute a C++17 compiler, `numpy`, and `pcbnew`, plus ROCm `hipcc` only for the optional HIP backend): KiCad 10 with its Python module (`pcbnew`) and `kicad-cli`, a build of this
router, git, a Rust toolchain (`cargo`), `pip install numpy scipy shapely` for KiCad Routing
Tools, and for Freerouting 2.5 or later a Java 25 runtime (`sudo apt install openjdk-25-jre-headless`;
the jar is class file version 69). Both pcb-routing and gpuroute import `pcbnew` in their KiCad
scripts: run `other_routers.py` with the Python that has `pcbnew` (`/usr/bin/python3` on Ubuntu),
or `update` records them as failed with that reason.

```bash
python3 tools/other_routers.py update ~/routers
python3 tools/bench.py --demos --route-timeout 1200 --json compare.json --md compare.md \
  --router hyperroute=build/hyperroute --others ~/routers/routers.json
```

To install only `gpuroute` outside the repository (CPU backend by default, or opt-in ROCm HIP):

```bash
python3 tools/other_routers.py update ~/routers --only gpuroute
python3 tools/other_routers.py update ~/routers --only gpuroute --releases
python3 tools/other_routers.py update ~/routers --only gpuroute --gpuroute-backend hip
python3 tools/other_routers.py update ~/routers --only gpuroute,gpuroute-hip
python3 tools/bench.py --out bench-out --json gpuroute.json --route-timeout 1200 \
  --others ~/routers/routers.json BOARD.kicad_pcb
```

Runs made one router at a time (`update DIR --only fastroute`, then `bench.py --json fastroute.json
--others DIR/routers.json`) are joined into one table with
`python3 tools/bench.py --merge hyperroute.json fastroute.json --md compare.md`.

**Use the newest version of each tool in a new comparison** (Lee, 2026-12-22). For Freerouting, that is 2.6.0 or a later release.
Run `update` first and record the versions. Do not compare a new run with an old record of a different version. KiCad stays at 10.0.9.

`update` never pins a version: every run fetches and builds the latest of each router.

- The tool builds fastroute, AutoRoute, KiCad Routing Tools, pcb-routing, TraceMaker, gpuroute, Topola, GridLess and Kelvin from source.
  It uses the latest commit on the default branch. The `--releases` option selects the latest `vX.Y.Z` tag.
- The update tool reads the class version of the main class in the Freerouting jar.
  If Java is too old, the tool gives the necessary version and the installed version.
  Set `KR_JAVA` to the Java 25 executable for Freerouting 2.6.0.
- Freerouting, run from its release jar, is taken at its newest release; pre-releases are
  skipped.
- Use `--only` to select routers. For example, `--only fastroute,krt,pcb-routing,gpuroute,topola,gridless,kelvin` selects seven routers.
  The `--gpuroute-backend hip` or `--only gpuroute-hip` option builds the optional ROCm HIP library and adds a separate `gpuroute-hip` entry.
  If a download or build fails, the manifest gives the reason. The other routers can still run.

`routers.json` holds each router's command template, version, backend, binary path, and binary
SHA-256. `bench.py` writes a `provenance` object on every external router row in `--json` output.
That object records `backend`, `binary_sha256`, sanitized stage commands, per-stage exit codes,
`failed_stage`, active wrapper `shims`, any `format_downgrade`, and `zone_refill`. Java is `$KR_JAVA`
if set, else the newest JDK under `/usr/lib/jvm`.

You can also give any router by hand with `--router`, for example
`--router "fastroute=/opt/fastroute -de {dsn} -do {ses} --max-time=1190"`.

How routers are given:

- `LABEL=` names the router's column; without it the label comes from the file name.
- The `hyperroute` binary gets the project's rules as options and writes a JSON report.
  Options after `--` go to it only.
- A path ending in `.jar` runs as Freerouting, headless (`--gui.enabled=false -da`), with
  `$KR_JAVA` (default `java`). The example above uses a template instead so it can pass
  `--router.max_threads=0` (all cores; Freerouting's default is one less than the cores).
- A **template** with `{dsn}` and `{ses}` runs any DSN → SES router. Its session is scored
  whatever its exit code (AutoRoute exits 2 when it leaves something unrouted).
- A template with `{pcb}` and `{pcb_out}` runs a router that reads and writes KiCad boards.
  Pours it adds are refilled under the project's rules before scoring.
- `--route-timeout` caps each router run. A router that keeps its best result on disk
  (hyperroute with `--time-limit-s`, fastroute) is scored with what it had. Freerouting
  writes its session only at the end, so a capped Freerouting run scores nothing. The same
  holds for pcb-routing: its bridge has no time limit and writes the board when it has finished.
- `--keep-pours` keeps copper pours; hyperroute is then told `--skip-net` for their nets.

## Reading the results fairly

- **Kelvin** runs outside the HyperRoute engine and plugins (plan item 495).
  The update tool uses `cargo build --release -p kelvin-cli --bin kelvin`.
  The [29-board check](../bench/sweeps/2026-12-27_item495-kelvin/README.md) used Kelvin 0.2.6 at commit `0d1240dd7`.
  The PC was in use. The 120 s limit differs from the 1,200 s limit in the benchmark workflow.
  The times do not show relative speed.

  On Linux, `tools/other_routers.py run-kelvin` calls `tools/kelvin_adapter.py`.
  The adapter uses private copies of the stripped board and the original project rules.
  It sets `KELVIN_OFFLINE=1` and uses `unshare -rn` to block network access.
  If the system cannot isolate the network, the adapter reports `unavailable`.
  It rejects a change to a source file or a design rule.

  KiCad 10.0.9 found no open pad groups on 19 boards. Seven boards had open pad groups.
  KiCad found no new DRC violations on the 26 boards with scores.
  Three runs failed. The [record](../bench/sweeps/2026-12-27_item495-kelvin/results.json) gives each reason.
  Kelvin routed 5,383 of 7,523 connections across both suites.

  To repeat the procedure with the latest Kelvin version, use the Python interpreter with `pcbnew`.
  Set `ROUTERS` to a directory outside the repository.

  ```bash
  python3 tools/other_routers.py update "$ROUTERS" --only kelvin &&
  python3 tools/kelvin_adapter.py evaluate --kelvin-dir "$ROUTERS/kelvin" \
    --demos --boards bench/corpus/krt --time-limit 120 --out kelvin-out --json kelvin.json
  ```

- **Topola** ([`codeberg.org/topola/topola`](https://codeberg.org/topola/topola), official mirror
  [`mikwielgus/topola`](https://github.com/mikwielgus/topola), MIT, added 2026-12-25) builds from
  source with `cargo build --release -p topola-cli` and runs out of process through
  `tools/other_routers.py run-topola` (`topola {dsn} -o {ses}`). Its adapter reports a build
  failure, a crash, and a time limit as separate outcomes (`build_failure`, `crash`, `time_limit`)
  in `row["provenance"]["outcome"]`. By default, `topola-cli` runs single-layer planar routing on
  layer 0 with no vias and a fixed 0.1 mm band width (`routed_band_width: 100.0`). In the
  [29-board public check](../bench/sweeps/2026-12-25_item238-topola-gridless/README.md) at commit
  `2d92f8d9` (KiCad `10.0.9`, 120 s cap, PC in use, no speed claims), Topola scored 7 of 29 boards
  (0 clean, 14 of 7,523 net connections, at least 1,530 new DRC violations dominated by
  `track_width`), crashed with Specctra DSN parse panics on 16 boards, and hit the 120 s time limit
  on 6 boards. All 7 scored boards gave byte-identical `.ses` outputs across two runs.

- **GridLess** ([`bat654321/GridLess`](https://github.com/bat654321/GridLess), MIT, added
  2026-12-25) builds from source with `cargo build --release -p gridless-cli` and runs out of
  process through `tools/other_routers.py run-gridless` (`gridless route {pcb} -o {pcb_out}`). Its
  adapter reports a build failure, a crash, and a time limit as separate outcomes (`build_failure`,
  `crash`, `time_limit`) in `row["provenance"]["outcome"]`. By default, `gridless route` tries
  three connection orders (`Width`, `Cost`, `Short`) and calls `kicad-cli` internally when on
  `PATH`; `bench.py` still refills zones and checks DRC with KiCad `10.0.9`. In the
  [29-board public check](../bench/sweeps/2026-12-25_item238-topola-gridless/README.md) at commit
  `22e9a10a` (`v0.2.0`, KiCad `10.0.9`, 120 s cap, PC in use, no speed claims), GridLess scored 10
  of 29 boards (6 clean with zero new DRC violations, 463 of 7,523 connections, 15 new DRC
  violations on the other 4 scored boards), crashed with Rust panics on 10 boards (6 in `mesh.rs`
  and 4 in `spade` CDT), and hit the 120 s time limit on 9 boards. Nine of the 10 scored boards
  gave byte-identical `.kicad_pcb` files across two runs; `splitflap_driver` wrote the same 1,435
  copper items and got the same KiCad score (`199/201`, 1 clearance violation) in a different item
  order.

- **gpuroute** ([`mikehoyer/gpuroute`](https://github.com/mikehoyer/gpuroute), MIT, added
  2026-12-20) runs out of process through `tools/other_routers.py run-gpuroute` in three stages:
  `export`, `route`, and `import`. Its default manifest entry builds and runs the deterministic
  CPU core (`libgpuroute_cpu`). The ROCm HIP core (`libgpuroute_hip.so`) is opt-in through
  `--gpuroute-backend hip` or `--only gpuroute-hip` and uses the separate label `gpuroute-hip`.
  Because `gpuroute`'s KiCad bridge targets KiCad 7 to 9, the export and import stage wrapper
  installs KiCad `10.0.9` compatibility shims on the loaded `pcbnew` module (`GetDoNotAllowZoneFills`,
  `SetDoNotAllowZoneFills`, `GetLocalZoneConnection` on pads and footprints, two-argument
  `GetBoardPolygonOutlines`, and null local clearance conversion to `0`) and lists every active
  shim in `row["provenance"]["shims"]`. The import stage always passes `--no-drc --no-fill` to
  `gpuroute`'s importer so `bench.py` refills zones and checks DRC in the common KiCad `10.0.9`
  pipeline. If `gpuroute.route` exits non-zero after writing a valid `gpuroute-solution` file,
  the wrapper still imports the partial copper for KiCad scoring and keeps the non-zero route
  exit code in stage provenance. If any stage fails without usable output, `provenance.failed_stage`
  names that stage (`export`, `route`, or `import`).

- **tscircuit's row is the router and this repository's bridge together** (added 2026-11-22).
  Its router does not read Specctra files, so `tools/tscircuit_bridge.py` hands it the board as
  SimpleRouteJson and writes its traces back as a session. What that format has no place for
  is lost on the way in: net-class clearances (one clearance for the board), pad shapes (every
  pad and keepout is its bounding rectangle, so an oval or a turned pad is larger than it is),
  and copper already on the board. KiCad's DRC still charges the router with every rule it was
  not told. Its pipeline also returns traces only when it solves the whole board: a board it
  gives up on scores nothing routed, where the other routers keep what they managed. It is
  taken from npm at its newest release, not built from source (a source build fetches a dozen
  further git repositories). First results, version 0.0.1154, 2026-11-22: on the cloud machine, ecc83-pp 20 of 20 in
  1.6 s with 2 new DRC violations and StickHub not solved ("No path for /LED4"); in the
  workflow's first whole run (pull request #71), 990 of 2875 over the 8 demos with 1807 new
  DRC violations. How much of either figure is the bridge's rectangles and single clearance is
  not known.

- **TraceMaker** (added 2026-11-29) is built at the tip of its `main` with its own `cpu-only`
  CMake preset (`macos-cpu` on a Mac), with its tests, Python module and `-Werror` turned off,
  and run as `tracemaker route {pcb} -o {pcb_out} --time-total {time_limit}`: its defaults
  apart from one time limit for the whole run. Those defaults include a rescue pass that routes
  at reduced clearance (`--relax`) and moves the tracks back out to the board's rules; a result
  is kept only if it is better. It has no native Windows build (its README says the Linux
  release may run under WSL2, untested), so on Lee's PC it would need WSL2. It writes the
  board when it finishes, so a run that the 1200 s cap stops scores nothing, as for
  Freerouting and pcb-routing. The workflow's runner is Ubuntu 24.04 with GCC 14; TraceMaker's
  own CI builds on Ubuntu 26.04 with GCC 15, so a build failure on the runner may be ours to fix.
  With its default 8-variant portfolio on 8 threads (`--search-mem 4096` MB per search in each
  concurrent variant), routing `video` (312 × 107 mm, 4 copper layers) exhausted the 16 GiB
  hosted runner and terminated the runner VM on all six runs after `#131`, losing the seven
  demos that had already finished ([diagnosis](../bench/sweeps/2026-12-13_e5-tracemaker-demos/README.md)).
  `.github/workflows/benchmark.yml` therefore splits TraceMaker's demos job into three shards
  (`small`, `coldfire`, `video`) and runs routing inside a memory-bounded systemd cgroup scope
  (`OOMPolicy=continue`, reserving 2.5 GiB for the OS and runner) so a memory spike on one
  board kills only the router process and `results table` still merges every router's rows.
  Its licence is GPL-3.0: benchmarking it is fine, and any idea taken from it is written here
  from scratch, as everything here is.
- **What KRT does beyond routing**, feature by feature against HyperRoute, is in
  [KRT_PARITY.md](KRT_PARITY.md) (Lee, 2026-11-23: HyperRoute is to support all of it). The
  benchmark runs KRT's `py_router/autoroute.py`, its whole-board chain: planes, fanouts,
  capacitor moves, differential pairs and route passes. 21 of the boards KRT ships are in
  `bench/corpus/krt` ([BENCHMARKS.md](BENCHMARKS.md), "The KiCad Routing Tools boards"), and since
  2026-11-23 the comparison on `main` routes them too, as a second suite: one job per router
  and suite, one table per suite. Its first run (2026-11-23, run 45143482009) took under three
  hours, the slowest job being fastroute's on the 21 boards; a router stopped by the cap on
  many more of them could still run past a job's six hours, and is then named in the table as
  having no result, as tscircuit was on that run when its runner was shut down.
- Each router runs with its own defaults apart from the time cap and thread count. In
  particular, **KRT applies its own fab-floor rules** (0.1 mm track and clearance on the demo
  boards) and rewrites the net classes in its output project. Scored against the board's own
  rules, which is what the designer asked for, most of its DRC violations are `track_width`
  and `clearance` errors from that choice. It also pours a ground plane where it sees one.
- Freerouting and fastroute neck tracks down at pins below the project's minimum track
  width, which KiCad doesn't write into the DSN, so KiCad reports `track_width` errors.
  hyperroute is given the project's minimums by the harness. fastroute's
  `--router.min_trace_width_um` would avoid this, but the benchmark runs every router with its
  defaults.
- `kicad-cli` lists at most 199 violations of one type. A count that reaches it is a lower
  bound, and the history page marks it with `+`.
- Freerouting writes its session only when it finishes, so a run stopped at the cap scores
  nothing. fastroute and hyperroute keep their best result so far.
- **pcb-routing is run through its own KiCad bridge** (`tools/kicad_route.py` in its
  repository) with that bridge's defaults: it reads the net classes from the board, adds
  0.002 mm to every clearance for its grid, and refills zones itself. Its engine accepts at
  most seven routing layers and refuses a board whose grid exceeds its `--max-states`; such a
  board scores nothing. It lays the nets of an attempt one after another on one core and
  uses threads only to run several attempts side by side; the bridge's default is one attempt,
  so here it runs single-threaded, and its "same output at any thread count" follows from
  that.
- hyperroute is deterministic for a given build. fastroute's parallel mode is
  deterministic for any thread count. Freerouting's optimiser isn't: run it more than once
  if a difference looks small.
- **fastroute late-2026 additions** ([`parisxmas/fastroute`](https://github.com/parisxmas/fastroute),
  audited 2026-12-15): added `--live` (local browser live routing viewer), `--initial-session`
  (session resume), `--tune` (length/skew tuning), `--pairs` (differential pairs),
  `--no-neckdown-classes`, direct plane targeting / rippable plane vias / fixed zone-stitching
  via equivalence, `--obstacle-zones=NET_OR_CLASS`, and existing-copper load normalization.
  Clean-room HyperRoute items 85, 86, and additions to items 17, 65, 67, and 68 track the
  corresponding capabilities without borrowing any GPL-3.0 code.
- Times on a 2-core VM understate tools that scale with cores. All routers were given all
  cores.

## External end-to-end layout benchmark (`ai-pcb-layout-boards`)

`tools/ai_layout_bench.py` evaluates HyperRoute on a user-supplied local checkout of
`mgwalkerjr95/ai-pcb-layout-boards`. That repository states no licence (`license: null`). This
repository copies no board, project, schematic, Gerber, or judge file from it.

The adapter verifies that the checkout exists, holds the required judge scripts (`referee.py`,
`same_rules_drc.py`, and `score.py`), and has a clean Git `HEAD` 40-character commit SHA. If the
checkout is missing, not a Git repository, or dirty, the adapter stops with a non-zero exit code.
Pass `--allow-unpinned` to run on a non-git or dirty checkout; the adapter records that flag in
the JSON output. All work runs inside an isolated scratch directory outside `--checkout`. After
all runs finish, the adapter re-hashes `--checkout` and fails if any file changed or appeared.

### Track 1: `place-route-pour` (unplaced starting kits)

Run HyperRoute (`--place missing --auto-planes`) and KiCad `10.0.9` zone refill on the three
unplaced starting kits (`buck`, `iox32`, `nvme_bridge`):

```bash
python3 tools/ai_layout_bench.py \
  --checkout /path/to/ai-pcb-layout-boards \
  --track place-route-pour \
  --router build/hyperroute \
  --work-dir /path/to/scratch/prp \
  --threads 16 \
  --out /path/to/results/ai_layout_prp.json
```

### Track 2: `route-only` (stripped placed boards)

Copy the 23 placed boards into scratch, strip tracks and vias while holding part placement fixed,
route with HyperRoute, and refill zones in KiCad `10.0.9`:

```bash
python3 tools/ai_layout_bench.py \
  --checkout /path/to/ai-pcb-layout-boards \
  --track route-only \
  --router build/hyperroute \
  --work-dir /path/to/scratch/route-only \
  --threads 16 \
  --out /path/to/results/ai_layout_route_only.json
```

### Run both tracks and filter boards

Use `--track all` to run both tracks in one deterministic report. Use `--boards LIST` (for example
`--boards buck,iox32` or `--boards buck/start`) to run a subset:

```bash
python3 tools/ai_layout_bench.py \
  --checkout /path/to/ai-pcb-layout-boards \
  --track all \
  --boards buck,iox32,nvme \
  --router build/hyperroute \
  --work-dir /path/to/scratch/all \
  --out /path/to/results/ai_layout_all.json
```

### Recorded outputs

For each board, the JSON output records:

- Git commit SHA, clean or dirty state, sorted input file SHA-256 hashes, and output board SHA-256.
- Sanitized stage commands, KiCad `10.0.9` version, and router expansion count and budget.
- External `referee.py --finished`, `same_rules_drc.py` (filtered violations and excluded
  categories), and `score.py` results.
- Raw all-severity KiCad DRC categories alongside HyperRoute's new-DRC-by-identity check.
- `kicad-cli pcb drc --schematic-parity` results whenever a companion `.kicad_sch` file exists.
- Via count and total track length (`mm`) side by side for comparison against published runs.

## Run HyperRoute from Copperhead

Use the [Copperhead PCB engine revision](https://github.com/copperheadhq/copperhead/tree/313cc2a6a6d76b498f5a2d6fcef3828b75375aca).
These steps use its `EngineRegistry` and `ExternalPlugin` interfaces.
They do not apply to a Copperhead release without `src/pcb/engines`.

1. Build the HyperRoute CLI as shown in the [README](../README.md).
   Keep the AGPL-3.0-or-later executable separate from Copperhead.
2. In the Copperhead source directory, install its locked packages with
   `npm ci --ignore-scripts`. Compile with `node node_modules/typescript/bin/tsc -p tsconfig.json`.
   Set `COPPERHEAD_ROOT` to the absolute path of this directory.
   Set `COPPERHEAD_HYPERROUTE` to the absolute path of the HyperRoute executable.
   Keep Node.js 20 or later on `PATH`.
3. Copy [the engine directory](../tools/copperhead/) to
   `.copperhead/engines/hyperroute/` in the board project. Keep the file names
   `manifest.json` and `run`. On Unix, give `run` execute permission.
4. In the Copperhead host, use the following code with absolute paths for
   `repoRoot`, `boardPath` and a new `runDir`. The default router list does
   not discover external engines. Pass the registry to `routeBoard`.

```js
import { defaultRegistry, routeBoard } from './dist/pcb/engines/route.js';
import { join } from 'node:path';

const registry = defaultRegistry(repoRoot);
const { rejected } = await registry.discover([join(repoRoot, '.copperhead', 'engines')]);
if (rejected.length) throw Error(JSON.stringify(rejected));
if (!registry.get('router-hyperroute')) throw Error('HyperRoute is missing');
const run = await routeBoard({
  repoRoot, boardPath, runDir, registry, routers: ['router-hyperroute'], mode: 'single',
});
```

The host writes a routing job and calls `run --job job.json --out result.json`.
The adapter uses Copperhead's DSN writer and SES reader. It starts HyperRoute
with one thread in a new directory under the work directory. The result gives
the installed engine version. Exit code 2 means a partial route. Check the
unrouted net IDs and the verifier results before you accept a board.

Use a full board with 2 to 6 copper layers and through vias. This layer limit
comes from Copperhead. Use the default board rules. The adapter replaces the
routes. It refuses net or region selection, preserved routes, zones, cutouts,
keepouts, net class overrides, hard constraints and strategy settings.
Each copper layer must occur once. A through via can list the outer
layers in either order. The DSN writer rounds sizes to whole micrometres.
The adapter stops if the rounded track width, via diameter or drill size
is below the corresponding minimum in the job.
It does not tune pairs or lengths. It needs no network connection.

Copperhead does not put all KiCad project rules in the job. Keep the
original board, project and custom rules together. Run KiCad DRC with
these files before you accept the result.

### Check the adapter

From the HyperRoute root, run `node tests/copperhead_engine.mjs`.
This test uses the source engine directory directly. It checks discovery,
the upstream manifest and job schemas, eligibility and unsupported jobs.
It also applies the [saved session](../bench/sweeps/2026-12-19_item111-engine/README.md)
and checks the copper with Copperhead. This step does not run HyperRoute.
For the live test, put KiCad 10.0.9 on `PATH` and add `--live`.
The test routes the synthetic [completion board](../bench/corpus/copperhead/test/fixtures/microboards/completion/)
twice. It compares the copper and net IDs, checks the result schema and applies
the route to a copy. Copperhead and KiCad check that copy.
