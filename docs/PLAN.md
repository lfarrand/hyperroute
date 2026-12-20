# HyperRoute: implementation plan

First written 2026-11-18 against `main` = `ad2ffbd`. **Re-assessed 2026-11-19 against `main` =
`3e7e529`** (pull requests #1 to #24 merged): six of the first 20 items are done, six items are
added (21 to 26), and the order of work has changed. With the 14 still open, that is 20 open items.
**Revised the same evening against `main` = `f8c6c7b`** (#26 merged, so 19 are open): the next ten
items are named, chosen for speed and completion (section 1, "the next ten").
**Revised 2026-11-20 against `main` = `f9f06f5`** (#35 merged): the gap to the other routers is
set out board by board, three items are added (27 to 29), the cores come first, and the order of
work is a set of waves with a dependency graph, for several implementing sessions at once
(section 1, "2026-11-20", and section 4). **The same evening, against `main` = `ca58967`** (#36
merged): the first thread sweep on Lee's PC is in, item 22 is done, the bars for the cores have
measured starting points, and the cap on sessions is gone (decisions 19 and 20).
**Revised 2026-11-21 against `main` = `6603df8`** (#43 merged): two items are added on Lee's word
(30 and 31), both after the gap is closed; nothing is reordered (section 1, "2026-11-21").
**Revised again the same day**: three items are added
on Lee's word (32, 33 and 34), from the fourth literature round; nothing is reordered (section 1,
"2026-11-21: the fourth literature round").
**Revised 2026-11-21, evening, against `main` = `170c3ee`** (#53 merged; a revision Lee asked to
be written whatever the reassessment found): Lee's priority is **speed on the PC**. Item 35 is
added (the first benchmark record on the PC and the tools to measure there), the order of work
puts the speed items first, item 34 goes ahead of item 10, and what waited for the PC in no item
has a home (section 1, "2026-11-21, evening").
**Revised 2026-11-22 against `main` = `9ecbdb9`** (#70 merged), on Lee's request for a plan to
route the five incomplete demos completely: each open connection has a cause, six items are
added (36 to 41), items 14 and 15 wait for different things, and Lee's rule for parts off the
board is decision 30 (section 1, "2026-11-22: the completeness gaps, cause by cause").
**Revised 2026-11-23 against `main` = `94b14aa`** (#80 merged), on Lee's word: automatic
placement, with thermals, becomes eight items (42 to 49) and six decisions (35 to 40). They are
a later phase, after the gap is closed and after the release; no item already here is
reordered, renumbered or changed (section 1, "2026-11-23: placement, with thermals").
Later the same day Lee said how the part data is fetched: inside the run, from two named
services, and cached. Decision 38 and item 43 were rewritten for it; nothing else moved.
**Revised 2026-12-13 against `main` = `30798399`** (Step K3 / decision K4): the remaining features
of [KRT_PARITY.md](KRT_PARITY.md), grounded in Step K1's 1,045-open KRT cause ledger (PR #154
against `krt-boards/0008`), become eight costed plan items (**65 to 72**, Phase N) queued in step 9
after speed, completeness and v0.2 and before placement with thermals (decisions 27, 34 and 40).
TopoR's 15 numbered gaps ([TOPOR_COMPARISON.md](TOPOR_COMPARISON.md)) are cross-checked against
those items and put to Lee as decision 41; no existing item (1 to 64) is reordered, renumbered or
changed.
**Revised 2026-12-14 against `main` = `c818e5cb`** (reconciling #183, #164 C3, #157 C6, #184 S5,
#185 M3, #186 C7 and open PR #187 S9/S10/MC1): items **39** (#164) and **16** (#157) are marked
done (`pc/0018` and `krt-boards/0011` are the latest default PC records), and the approved 6-stage
**Multicore Compute Utilization Plan (`MC1`–`MC6`)** is added as items **73 to 78** (Phase O) in
waves 1–3 under a dedicated `multicore compute` lane (section 1, "2026-12-14: multicore compute
utilization"). No existing item (1 to 72) is renumbered.

**20 December 2026, against `main` = `e1710500` ([#352](https://github.com/lfarrand/hyperroute/pull/352)), item 141.**
[Item 141](#141-pin-pair-topology-and-delay-constraints-fly-by-t-and-star)
([PR #323](https://github.com/lfarrand/hyperroute/pull/323)) is `done 2026-12-20`. Of **198 items,
99 are done, 10 are in progress, 88 are open and 1 is blocked** (the twenty items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 141, 164, 165, 166, 167, 172, 173` and `174`).

**20 December 2026, against `main` = `85e8a01a` ([#351](https://github.com/lfarrand/hyperroute/pull/351)), item 166.**
[Item 166](#166-read-native-cadence-allegro-boards)
([PR #352](https://github.com/lfarrand/hyperroute/pull/352)) is `done 2026-12-20`. Of **198 items,
98 are done, 10 are in progress, 89 are open and 1 is blocked** (the nineteen items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 164, 165, 166, 167, 172, 173` and `174`).

**20 December 2026, against `main` = `900c2c93` ([#349](https://github.com/lfarrand/hyperroute/pull/349)), item 165.**
[Item 165](#165-read-native-altium-designer-boards-and-project-variants)
([PR #351](https://github.com/lfarrand/hyperroute/pull/351)) is `done 2026-12-20`. Of **198 items,
97 are done, 10 are in progress, 90 are open and 1 is blocked** (the eighteen items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 164, 165, 167, 172, 173` and `174`).

**20 December 2026, against `main` = `28e96274` ([#338](https://github.com/lfarrand/hyperroute/pull/338)), item 167.**
[Item 167](#167-read-gerber-artwork-job-files-and-drill-data)
([PR #349](https://github.com/lfarrand/hyperroute/pull/349)) is `done 2026-12-20`. Of **198 items,
96 are done, 10 are in progress, 91 are open and 1 is blocked** (the seventeen items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 164, 167, 172, 173` and `174`).

**20 December 2026, against `main` = `0b30036c` ([#334](https://github.com/lfarrand/hyperroute/pull/334)), item 174.**
[Item 174](#174-run-native-stages-from-a-saved-routing-plan)
([PR #338](https://github.com/lfarrand/hyperroute/pull/338)) is `done 2026-12-20`. Of **198 items,
95 are done, 10 are in progress, 92 are open and 1 is blocked** (the sixteen items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 164, 172, 173` and `174`).

**20 December 2026, against `main` = `98494f77` ([#298](https://github.com/lfarrand/hyperroute/pull/298)), item 164.**
[Item 164](#164-a-common-board-input-contract-and-routing-eligibility-checks)
([PR #334](https://github.com/lfarrand/hyperroute/pull/334)) is `done 2026-12-20`. Of **198 items,
94 are done, 10 are in progress, 93 are open and 1 is blocked** (the fifteen items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 164, 172` and `173`).

**20 December 2026, against `main` = `6352f8ea` ([#347](https://github.com/lfarrand/hyperroute/pull/347)), item 104.**
[Item 104](#104-input-pre-flight-check-with-stable-refusal-codes)
([PR #298](https://github.com/lfarrand/hyperroute/pull/298)) is `done 2026-12-19`. Of **198 items,
93 are done, 10 are in progress, 94 are open and 1 is blocked** (the fourteen items marked done
since #266 are `89–91, 97, 99–101, 104, 105, 107, 114, 127, 172` and `173`).

**20 December 2026, against `main` = `7536b774` ([#346](https://github.com/lfarrand/hyperroute/pull/346)).**
Parallel CLI `ultra` deep research ([REPORT.md](research/cathode-2026-12-20/REPORT.md), as received)
and direct primary-source verification ([NOTES.md](research/cathode-2026-12-20/NOTES.md)) on
`https://cathode.ai` add Phase Z, items **192 to 198**, in a new `power intent and channels` lane in
Wave 12, plus dated notes on items `140`, `170` and `184`. Of **198 items, 92 are done, 10 are in
progress, 95 are open and 1 is blocked**. No existing item (1 to 191) is renumbered, reordered or
closed.

**20 December 2026, against `main` = `165cd5e3` ([#293](https://github.com/lfarrand/hyperroute/pull/293)).**
Parallel CLI `ultra` deep research ([REPORT.md](research/ai-pcb-layout-boards-2026-12-20/REPORT.md),
as received) and a direct read-only review ([NOTES.md](research/ai-pcb-layout-boards-2026-12-20/NOTES.md))
of `mgwalkerjr95/ai-pcb-layout-boards` (`afedc4a3`, no licence stated) add Phase Y, items **184 to 191**,
in a new `layout gates and benchmarks` lane in Wave 11, plus dated notes on items `104`, `136`,
`147`, `158` and `164`. Of **191 items, 92 are done, 10 are in progress, 88 are open and 1 is blocked**.
No existing item (1 to 183) is renumbered, reordered or closed.

**20 December 2026, after [#293](https://github.com/lfarrand/hyperroute/pull/293) (`165cd5e3`).**
Of 183 items, **92 are done, 10 are in progress, 80 are open and 1 is blocked**.
The thirteen items marked done since #266 are 89–91, 97, 99–101, 105, 107, 114, 127, 172 and 173.
Items 41, 94 and 96 now show partial results. Items 81 and 82 still need the tests in
their sections. The default route on the [29 boards](../bench/sweeps/2026-12-19_item94-escape-lanes/README.md)
connected 6,745 of 7,523 with no new KiCad 10.0.9 DRC violations.

**Revised 2026-12-18 after the checks for items 98 and 99.** The [PR review](#6-what-the-plan-rests-on-and-what-was-not-checked) adds Phase X, items **172 to 183**. At that point the plan had **183 items, 88 done, 8 in progress, 86 open and 1 blocked**. [Item 172](#172-reconcile-the-missing-3v3-layer-transition-on-glasgow) keeps the Glasgow track on the tree. Item 173 checks the original rules for all 29 boards at each fabrication tier.

**Revised 2026-12-17 after #265.** [PR #261](https://github.com/lfarrand/hyperroute/pull/261) closed item 88. At that point 79 of 171 items were done, 6 in progress, 85 open and 1 blocked.

**Revised 2026-12-17 against `main` = `d9895e06` (#260).** [Second FYTA and Sculta review](research/tool-trawl-2026-12-17/README.md). Decision 43 and Phase W add items **163 to 171**. The plan then had **171 items, 78 done, 6 in progress, 86 open and 1 blocked**. Item 147 moves to Wave 9 to use the Gerber reader. The independent solver run remains outstanding under item 150.

**Revised 2026-12-16 (night) against `main` = `d59a3ce9`** (two tools Lee named, read for what could be copied: `anarthrous-eda/FYTA` `dc904df9`, a thermal analyser for circuit boards, and `wrong-nebula/sculta` `bdf85539`, a 3D modelling engine that `wrong-nebula/forma` now redirects to; the notes are in [research/tool-trawl-2026-12-16/](research/tool-trawl-2026-12-16/FYTA.md)): twelve items (**150 to 161**, Phase V) are added in a new `thermal and practice` lane in step 8, and six open items gain a dated note (`96, 97, 104, 117, 126, 144`), which made 161 items. Lee then answered four questions the same night: a published measurement of somebody else's board counts as the measured board of decision 39, so item 155 no longer waits for him; the failure report of item 104's note is agreed; and the project adopts the latest KiCad when it is available (decision 42), which adds item **162** after item 136. The plan then stood at **162 items: 78 done, 6 in progress (`7, 17, 81, 82, 83, 84`), 77 open (`20, 41, 88–162`), and 1 blocked (`5`)**. No existing item (1 to 149) is renumbered, reordered or closed (section 1, "2026-12-16 (night): what FYTA and Sculta have that could be copied").
**Revised 2026-12-16 (evening) against `main` = `d59a3ce9`** (a review of all 48 items not done against the code, the tests, the records and the pull requests, then ten Parallel CLI deep-research runs archived as received in [research/parallel-deep-research-2026-12-16/](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md)): the review moves **no item to `done`** (nothing merged after `#259`), records three items as partly met (`94`, `97`, `102`) and corrects what remains on `41`, `81`, `82`, `83`, `84` and Step `K2`; the research adds twenty-three items (**127 to 149**, Phase U) in a new `research round` lane in step 7, bringing the plan to **149 items: 78 done, 6 in progress (`7, 17, 81, 82, 83, 84`), 64 open (`20, 41, 88–149`), and 1 blocked (`5`)**. No existing item (1 to 126) is renumbered, reordered or closed (section 1, "2026-12-16 (evening): review of the work, and the ten-track research round").
**Consolidated sprint closeout reconciliation on 2026-12-16 against `main` = `713f881e`** (55 pull requests merged since `c76daf1b`, 113 PRs merged across the 13–16 December sprint through PR `#258`): **28 items closed `done 2026-12-16`** (`14, 15, 18, 42–49, 53, 55, 61, 64–72, 79, 80, 85–87`), **5 items moved to `in progress`** (`17, 81, 82, 83, 84`, joining `7`), and default-settings PC records advanced to `pc/0026` (`2,803/2,835`, `5/8` complete including `coldfire 534/534`, `111.99 s` router) and `krt-boards/0019` (`3,932/4,688`, `10/21` complete, `251.61 s` router) — **`6,735/7,523` (89.5%) in `363.6 s` (`3.60×` vs `pc/0021 + krt-boards/0014`) with `0/29` new KiCad `10.0.9` DRC**. The plan now stands at **126 items: 78 done, 6 in progress (`7, 17, 81, 82, 83, 84`), 41 open (`20, 41, 88–126`), and 1 blocked (`5`)** (section 1, "2026-12-16: consolidated sprint closeout reconciliation").
**Revised 2026-12-16 against `main` = `b95aeeaf`** (`hminhphi/kicad-pcb-workflow` `7d457ccd` and `hminhphi/kicad-power` `12bd2987` trawl via Parallel CLI and GitHub API): eleven new workflow feature-parity items (**116 to 126**, Phase T: 10 new candidates plus 19 grouped gaps on existing items `42, 45, 46, 47, 49, 52, 65, 67, 68, 71, 92, 93, 98, 102, 104, 108, 112, 115`) are added in a new `workflow parity` lane in step 11, bringing the plan to **126 items: 50 done, 3 in progress, 72 open, 1 blocked**. No existing item (1 to 115) is renumbered, reordered or closed in this PR; sprint closeouts for items 1–87 wait for the consolidated post-benchmark reconciliation pass.
**Revised 2026-12-16 against `main` = `e11bff3e`** (Copperhead trawl via Parallel CLI on `github.com/copperheadhq/copperhead` `main` `f6a29b36` [`v0.15.1`], `pcb-placement` `313cc2a6`, `issue-141-layout-quality`, `copperbench`, `PCBGolf`, `copperhead.sh` and `docs.copperhead.sh`): eighteen new Copperhead feature-parity items (**98 to 115**, Phase S: `N1`–`N17` plus 13 grouped gaps on existing items `43, 46, 47, 54, 61, 67, 68, 71, 72, 93`) are added in a new `Copperhead parity` lane in step 10, bringing the plan to **115 items: 50 done, 3 in progress, 61 open, 1 blocked**. No existing item (1 to 97) is renumbered, reordered or closed in this PR; sprint closeouts for items 1–87 wait for the consolidated post-benchmark reconciliation pass.
**Revised 2026-12-16 against `main` = `8d88aa04`** (audit of every open and closed pull request `#1`–`#252` for remaining undone "What I would fix before shipping" items): ten grouped pre-ship hardening, packaging, harness, CLI/plugin, recovery, scaling and test-hygiene items (**88 to 97**, Phase R) are added in a new `pre-ship hardening` lane (with **88** placed ahead of **20**'s `v0.2` release tag and **89 to 97** queued in step 9), bringing the plan to **97 items: 50 done, 3 in progress, 43 open, 1 blocked**. No existing item (1 to 87) is renumbered, reordered, or closed in this PR; sprint closeouts for items 1–87 wait for the consolidated post-benchmark reconciliation pass.
**Revised 2026-12-15 (evening) against `main` = `c76daf1b`** (reconciling #202 CI speedup, #203 prior docs reconciliation, #204 Step S13 `--global-route` 8-demo re-measurement, PR #205 Step S14 `1×–16×` tiled-`video` two-level scaling, Lee's settled decisions `W1`, `S8`, `C9`, `S13`, `S12`, `C4`, `H3`, `M4`, dropping the old `AGENTS.md` KRT DRC exception, prioritizing Automatic Power Planes into Wave 1, and clean-room items audited from `parisxmas/fastroute` and `melihkarakelle/metalrouter`): items **11** (`S13`), **31** (`S14`/`S15` NO-GO on 3rd coarse level), and **32** (`M4`) are marked `done 2026-12-15`; **Automatic Power Planes (`17`, `65` [zone slice], `68`)** are pulled forward into Wave 1 alongside Lee-approved default promotions (`64` Step `S8`, `15` Step `C9`); and three clean-room items (**85 to 87**, Phase Q) are added, bringing the plan to **87 items: 50 done, 3 in progress, 33 open, 1 blocked**.
**Prior revision, 2026-12-15 against `main` = `76149457`** (reconciling PRs #197–#201 — **55 PRs merged** in the 13–15 December sprint: #197 prior docs reconciliation, #198 Step K2 Cause #2 `plan_no_terminal_pad_access()` + wide-class neck-down with exclusive PC records `pc/0021` and `krt-boards/0014` [`3,951/4,688`, `+102` KRT, `10/21` complete, `no-terminal` `202 -> 41`, `0` new DRC], #199 Step MC6(a) Zen 5 AVX-512 / AVX2 SoA exact-copper clearance, #200 Step MC5 opt-in `--parallel-astar` single-CCD `Q=8` sharded parallel A*, and #201 210-run exclusive Step M2 qualification of #199 and #200): items **77** (`MC5`) and **78** (`MC6`) were marked `done 2026-12-15`, completing all 6 Phase O items (73–78). Following 3-track Parallel Deep Research, Lee approved **Phase P** (**items 79 to 84**: next-wave CPU items `MC7`–`MC10` in the `multicore compute` lane and scoped RX 9070 XT GPU tracks `GPU1`–`GPU2` in a new `scoped GPU` lane), bringing the plan to 84 items. Default-settings PC records remain `pc/0021` and `krt-boards/0014`.
**Prior revision, 2026-12-15 against `main` = `fe54818a`** (reconciling 10 PRs merged since `c818e5cb`: #187
S9/S10/MC1, #188 prior reconciliation, #189 MC4 NO-GO, #190 MC2, #191 S7, #192 C8, #193 MC3 hybrid
tile-paged scratch, #194 M2 qualification for MC2/S7/MC3, #195 MC6(b) `--portfolio N`, and #196 M2
qualification for M3 step 10, hybrid MC3b KEEP and C8/C9 `video` A/B): items **12**, **13**, **73**,
**74**, **75** and **76** were marked done (45 done, 6 in progress, 26 open, 1 blocked); items **15**
and **78** moved to `in progress`; item **64** stayed `in progress` waiting solely on Lee's Step S8
`--wide-batch` default decision; and item **77** (`MC5`) became unblocked (`M3` and `MC3` done).

**Item numbers are kept and are not the order.** Other documents cite items by number
([LITERATURE.md](LITERATURE.md), [PERFORMANCE.md](PERFORMANCE.md), the benchmark records), so no
item is renumbered. The order of work is the list in section 4.

**The pull request that completes an item updates this file**: the status in the table of section 4
and in the item's own section, with the date, and the order of work. `tests/python/test_briefs.py`
fails if they disagree.

Numeric targets are proposals for Lee to adjust. Where a line says "hypothesis", it has not been
measured: measure before building on it.

## 1. Reassessment

### 2026-12-20. Cathode deep research: power-stage bridges, gate returns, Kelvin taps and ordered channels (Phase Z, items 192–198)

**Reviewed against `main` = `6041429` and Phase Y (2026-12-20).** Lee asked for Parallel CLI deep research on `https://cathode.ai`. The Parallel CLI `ultra` report ([REPORT.md](research/cathode-2026-12-20/REPORT.md), `trun_a9856c03704240288410518f0c29c6af`, kept verbatim) and our direct primary-source verification ([NOTES.md](research/cathode-2026-12-20/NOTES.md)) are archived under `docs/research/cathode-2026-12-20/`.

- **Product, licensing and clean-room boundary.** `https://cathode.ai` is operated by **Cathode Labs, Inc.** (San Francisco; Terms and Privacy Policy updated `2026-11-18`). It distributes a desktop editor (`0.1.1185` tested in `ai-pcb-layout-boards`; live installer `0.1.1577` observed `2026-12-20` on Windows x64 and macOS arm64, plus Linux x64 AppImage) built on a modified GPL-3.0-or-later KiCad `10.99` component (`https://cathode.ai/api/desktop-source`) paired with proprietary hosted models (`Cathode Pro` and `Lite`, `$24/month` Hobby and `$100/month` Pro, no headless CLI). Standard consumer terms allow retention of hosted chats and opened project files for evaluation and model training without a fixed expiration. We did not download or read Cathode's GPL-3.0 desktop source archive, and we copied zero files from `ai-pcb-layout-boards`. [OTHER_ROUTERS.md](OTHER_ROUTERS.md) records these verified facts.
- **What Cathode's public KiCad artifacts actually show.** Cathode publishes no routing paper, tool schema or changelog (`sitemap.xml` lists 23 URLs, 15 of them basic calculators; its unmanufactured STM32F042 race page was updated from `15 min 47 s` on 19 parts in `REPORT.md`'s cache to `5 min 42 s` on 18 parts live on `2026-12-20`). Its two independently judged boards in `ai-pcb-layout-boards` expose concrete structural choices rather than a faster maze router:
  - On `buck` (`7.7 min`, `85` segments, `29` vias vs `84–287` for other runs, `0 + 0` DRC), `/SW` uses **zero vias**: a 10-vertex `F.Cu` polygon pour (`priority 4`, solid `connect_pads yes`) bridges `Q1`, `Q2` and `L1` on top copper, nested with `F.Cu` `/VIN` and `/VOUT` pours (`priority 3`) inside a single 4-layer `GND` zone (`priority 0`), while a 2-layer `In2.Cu`/`B.Cu` `/VOUT` zone (`priority 3`) shares the `5 A` load through `5` vias at `L1`. `/HG` runs on `F.Cu` (`0` vias) beside an explicit `/SW` return trace, `/LG` crosses on `In2.Cu` with `GND` return vias at both ends, `/FB` taps `/VOUT` at `C6` away from `/SW`, and `F.SilkS` carries voltage/polarity text and `gr_circle` pin-1 dots. Input switching-loop inductance, `SW` ringing and `5 A` heating were explicitly left unsimulated.
  - On `iox32` (`11.7 min`, `449` segments, `35` vias, `2` ground zones, `0 + 0` DRC), all `32` LEDs (`D1–D32`) sit on one collinear row (`y = 23.90 mm`, `90°`) in channel order `0..31` above `J1`. `22` of `32` LED channels use `0` vias and `10` use `1` via, but total track length is `954.4 mm` — the longest of all ten runs (`524.3–954.4 mm`), showing that strict channel order trades wirelength for visual order and low via count.
- **Seven new clean-room items (Phase Z, items 192–198).** Deduplicating `REPORT.md` recommendations `R1–R9` and our board inspection against items `1–191` adds seven deterministic C++20 items with zero cloud or LLM dependencies:
  - **192 (`R1`):** terminal-aware outer-layer power-stage polygon bridges (`SW`, `VIN`, `VOUT`), priority-nested solid-connect zones inside outer ground pours, and linked multilayer parallel output zones with localized via transfer clusters (`src/power_planes.cpp` currently excludes `_SW` nets and requires disjoint per-layer split outlines).
  - **193 (`R2`):** asymmetric gate-drive and switching-return loop routing and audit (`HG` paired with `SW` return, `LG` paired with endpoint `GND` return vias, without imposing symmetric differential-pair impedance or skew).
  - **194 (`R3`):** physical Kelvin sense-tap branch-point contracts (verifying that `/FB` or current-sense copper taps at the filter capacitor pad downstream of the inductor and outside a switch-node keep-out, complementing item 188's resistive drop check) and routed local decoupling loop-path checks.
  - **195 (`R4`):** ordered repeated-channel placement macros (`channel_arrays` and isomorphic slice detection) that enforce pitch-locked, rotation-locked arrays and report the exact routed wirelength and via delta against free placement.
  - **196 (`R6`):** switching commutation-loop copper geometry and calibrated partial-inductance (`L_loop` in nH) audit on refilled copper, keeping PCB copper inductance separate from unknown package parasitics.
  - **197 (`R8`):** semantic pin-1 orientation and connector-polarity (`+`, `-`, `GND`, voltage) silkscreen audit accounting for rotation and back-side mirroring.
  - **198 (`R7`):** schematic-to-board parity (`kicad-cli pcb drc --schematic-parity` when `.kicad_sch` is present) and multilayer zone semantic preservation (layer sets, priorities, `connect_pads` modes and post-refill copper equivalence) across native serialization and `kicad-cli pcb downgrade`.
- **Folded into existing items and excluded scope.** Local ground-pour geodesic return detours around wide connectors (`R5`) fold into item `140`. Constraint-linked electrical-intent witnesses and `unassessed` assumption badges (`R9`) fold into item `170`. Schematic-parity scoring and channel-wirelength vs via reporting on `buck` and `iox32` fold into item `184`. Datasheet part selection, live distributor pricing, schematic capture and hosted chat stay out of scope.

### 2026-12-20. AI layout benchmark suites, `gpuroute` and sign-off gates (Phase Y, items 184–191)

**Reviewed against `main` = `6e7fa7df` (2026-12-20).** Lee asked for Parallel CLI deep research on `https://github.com/mgwalkerjr95/ai-pcb-layout-boards` (`afedc4a3`, latest commit 2026-12-18). The Parallel CLI `ultra` report ([REPORT.md](research/ai-pcb-layout-boards-2026-12-20/REPORT.md)) and our direct read-only source check ([NOTES.md](research/ai-pcb-layout-boards-2026-12-20/NOTES.md)) are archived under `docs/research/ai-pcb-layout-boards-2026-12-20/`.

- **Licence and corpus boundary.** The examined repository has no licence file (`license: null`). Copy no `.kicad_pcb`, `.kicad_pro`, `design.json`, Gerber or judge file from it into this repository. Item **184** builds an external adapter (`tools/ai_layout_bench.py`) that reads a user-supplied local checkout, runs both `place-route-pour` (from the unplaced `buck`, `iox32` and `nvme` starting kits) and `route-only` tracks in a separate scratch folder, and records the kit's `referee.py --finished`, `same_rules_drc.py` (retaining both raw and filtered KiCad messages), `score.py` and our own new-DRC-by-identity counts.
- **Comparators and KiCad `10.99` files.** The benchmark includes `mikehoyer/gpuroute` (`MIT`, `v0.3.1` of 2026-12-14, C++ PathFinder router, placer, fanout and DC sign-off tool for CUDA, ROCm HIP and CPU), `spikonado/sprocket` (`FSL-1.1` source-available), `BackplaneWorks/Backplane` (`MIT` workspace with `GPL-3.0-or-later` KiCad fork), and `cathode.ai` (commercial). Only `gpuroute` is a public MIT-licensed batch router not yet in `tools/other_routers.py`: item **185** integrates it with KiCad 10 export/import shims and backend provenance logging, while [OTHER_ROUTERS.md](OTHER_ROUTERS.md) records all four tools. `Sprocket`, `Backplane` and `Cathode` write KiCad `10.99` (`(version 20261031)`) files requiring `kicad-cli pcb downgrade`; items `104`, `136` and `164` gain a note so the native reader refuses `20261031` headers explicitly with a downgrade message.
- **Six deterministic verification gates from failures that survived `0` DRC and `0` opens.** All 23 initial layouts in the repository passed DRC and connectivity, yet subsequent checks exposed silent rule drops, rail brownouts, end-to-end channel skew, fragile slivers, surcharged via classes and reference-plane antipad slots. Six items turn those failure modes into deterministic C++ checks:
  - **186 (`--verify-against-input`):** rigid pad-pose fitting (rejecting unintended footprint mirroring), courtyard shrink/deletion detection, locked-part pose checks, outline and layer checks, net-partition checks with explicit ECO swap reconciliation, and pre/post-conversion invariants.
  - **187 (rule coverage pre-flight):** detect `.kicad_pro` `netclass_patterns` and `.kicad_dru` selectors that match zero board nets, including missing or extra hierarchical leading `/` prefixes (`USB_D_P` against `/USB_D_P` in `nvme_bridge.kicad_pro`).
  - **188 (per-pin loaded `V_min` sign-off):** check supplied voltage at every participating IC supply pin (`V_pin >= V_min`, catching `pd-hub`'s `0.890–0.912 V` vs `1.08 V` drop on `1.2 V`) across filled zones, tracks and via barrels, while separating power-delivery paths and parallel stitching-via arrays from high-impedance feedback/bias sense tracks (`gpuroute-signoff` false positives).
  - **189 (whole-channel differential pairs):** trace multi-net differential channels across series AC-coupling capacitors, ESD pads and 2:1 USB-C muxes in both plug orientations (`pd-hub/checks/pair_lengths.json`), reporting end-to-end skew, polarity inversions, `> 1.5 mm` ESD stubs and uncoupled pad-launch impedance jumps.
  - **190 (Gerber sliver erosion, hole classes, surcharges and five seeded faults):** re-test Gerber/drill connectivity after eroding copper narrower than `min_track_width`, separate PTH/via/NPTH hole-wall clearances, distinguish hard fab limits from small-via and filled/capped via-in-pad surcharges, and verify five synthetic Gerber/drill mutations.
  - **191 (merged via-antipad plane slots and same-net etching slivers):** detect tightly pitched via rows whose plane-clearance antipads merge into continuous slots beneath high-speed pairs or hot loops, and detect `5–50 µm` same-net via/meander-to-pad gaps that risk acid traps or meander shorts (`nvme/two-pass`).
- **Left out on purpose.** Empty-folder circuit and BOM generation (`nvme/prompt-start`, `pd-hub` schematic drafting), missing-firmware checks (JMS583 flash), and vendor live price quoting remain outside the placement, routing and board-verification engine.

### 2026-12-17. What changes after the second review

- **Power.** The placement reader stores footprint properties. The thermal calculation never
  selects a declared operating loss from them. Item 163 closes that gap while keeping existing
  inference available. Item 150 now explicitly owns item 45's outstanding independent trace comparison.
- **Formats.** Lee requested direct Altium, Allegro and Gerber input. This supersedes the exclusion
  in the first review. Item 164 defines what a reader must establish before each operation. Items 165–167
  implement the readers separately. Item 168 proves the workflow without KiCad. Item 147 still
  compares manufactured connectivity with an independent netlist.
- **Evidence.** The [FYTA review](research/tool-trawl-2026-12-17/FYTA.md) covers viewer state,
  chassis contacts, heatsinks, flow, performance, tests and all ten study files. The
  [Sculta review](research/tool-trawl-2026-12-17/SCULTA.md) separates measured file sizes,
  published logs and reproducible ordering examples. Items 169–171 cover shared cooling paths,
  finding locations and preview history. Item 144 also checks live-view ordering.

### 2026-12-16 (night): what FYTA and Sculta have that could be copied (Phase V, items 150–161)

**Read against `main` = `d59a3ce9` (2026-12-16).** Lee named two tools and asked what could be copied from them. Each was cloned and read as text by a read-only session; nothing in either was run. The two notes, with every feature, where it is in the tool's files and its verdict, are in [`docs/research/tool-trawl-2026-12-16/`](research/tool-trawl-2026-12-16/FYTA.md). The main claims about this repository were then checked by hand, and the figures quoted from the tools were read in their own files.

- **FYTA** (`anarthrous-eda/FYTA` at `dc904df9`, `AGPL-3.0-or-later`, Python) is a thermal analyser for circuit boards. Its steady-state layered model is the one `src/thermal_dc.cpp` already solves, and it has no Joule heating and no electro-thermal loop, which HyperRoute has. It goes further in how heat enters and leaves the board. **Eight became items 150 to 157:** verification cases with published answers (150), sub-layers in thick laminate (151), a junction node from the θJC and θJB that item 43 already stores and nothing reads (152), surface loss that depends on temperature and orientation, with radiation (153), forced air (154), validation against published measured boards, which Lee approved under decision 39 (155), where each part's heat goes and thermal what-ifs (156), and a local data-sheet folder as a part-data source (157).
- **Sculta** (`wrong-nebula/sculta` at `bdf85539`, `GPL-3.0-or-later`, Rust; `wrong-nebula/forma`, the address Lee gave, redirects to it) is a 3D modelling engine. Nothing in it is about circuit boards, and no 3D feature is worth copying: KiCad exports the 3D model of the board HyperRoute writes. Its engineering practice gives **four items, 158 to 161:** two fabrication checks (drill depth to diameter, inside-corner radius of the outline), a finding-code reference checked against the source, one-line errors with the nearest name, and a CI guard against user-home paths in tracked files (19 tracked files outside `bench/corpus` hold one today).
- **Folded into open items**, as a dated note at the head of each: `96` (refinement near heat sources; aggregation multigrid), `117` (a solver entry and temperature panels), `126` (bore fill and plating by via kind; a two-grid check at run time), `97` (a method for `segments_intersect` symmetry), `104` (a failure written as JSON, approved by Lee that night) and `144` (a salted-hash build that would expose an output that depends on container order).
- **Already built, so no item:** Joule heating and the electro-thermal loop; the layered model itself; part classification and online part data (items 43 and 44); snapshots and rollback; schema versions; documented exit codes; differential and byte-identity checks; an SVG report and a 3D viewer.
- **Kept for later, not items** (what would bring each forward): one spread power figure for parts not entered one by one (a user who asks); verification of touched copper only, under a fingerprint of what was already proved clean (a profile in which whole-board verification is a measurable share of a run once items 82 and 83 call their engines from a routing phase: today it runs a few times per run).
- **Still outside this plan.** Full 3D airflow simulation, a separate desktop viewer, STEP editing, mesh booleans and an MCP server. Decision 43 brings the three board readers into scope. Item 169 takes up explicit cooling contacts.
- **Lee's answers, the same night.** A published measurement of somebody else's board counts as the measured board of decision 39 ("Item 155 - yes"), so item 155 waits only for items 152 and 153. The failure report in item 104's note is agreed ("ok"). The project adopts the latest KiCad when it is available ("I want to adopt the latest version of KiCad when available"): that is decision 42, item 136 keeps the baselines on `10.0.9` only for its own run, and item **162** moves the pins, the baselines and the records to `11.0.0` when it is released. Issue `#139` was closed at his word. The full gate was started by hand on `main` at `d59a3ce9` the same night and passed (run `49927949599`, on GitHub's hosted runner with KiCad `10.0.9`; it does not use the PC): all eight demos, 0 new DRC violations on each, and no regression against `FULL_BASELINES` (`video` 1432 of 1458, `interf_u` 198 of 200, `StickHub` 222 of 226, the other five complete).
- **A data race found by CI on #260.** The thread-sanitizer job failed once on the second commit, which changes no code (job `153875003026`): `soft_keep_away_penalty` (`src/router_search.cpp:261`) reads the routed copper of a keep-away partner net from the shared state while another worker of the same `route_pass` batch is rerouting that net (`tests/test_dru_router.cpp`, "DRU router: bit-identical determinism across 1, 4, and 8 threads"). The function came with item 67 (`#249`). It is reached only when two nets have a soft keep-away between them (`--keep-away` with a soft distance, or a rule of a loaded `.kicad_dru` file), it is intermittent, and it can make such a route depend on timing, which the `1t == Nt` gate forbids. On 17 December, [PR #264](https://github.com/lfarrand/hyperroute/pull/264) reported five consecutive passing ThreadSanitizer runs at `1f531c04`. All 29 default sessions were unchanged. None of those inputs activates soft keep-away, so the dedicated DRU tests cover the race.
- **Two things in FYTA's own files do not agree**, and item 155 is written with that in mind: one document says no comparison with a measured board has been made and another says validated to about ±15% of the rise; and the one measured value a test asserts is the point a model input was fitted to.

### 2026-12-16 (evening): review of the work, and the ten-track research round (Phase U, items 127–149)

**Reviewed against `main` = `d59a3ce9` (2026-12-16; nothing merged after `#259`, no pull request open).** Each of the 48 items not done was read against the code, the tests, the benchmark records and the pull requests. Nothing was built, routed or timed for the review.

- **No item moves to `done`.** The statuses of `#259` hold: 78 done, 6 in progress (`7, 17, 81, 82, 83, 84`), 1 blocked (`5`). The counts, the newest records (`pc/0026`, `krt-boards/0019`) and the links of `#259` were checked and are right.
- **Three items are partly met; their status stays.** `94`: `coldfire 534/534` on KiCad `10.0.9` holds since `#255`; its other bullets are open. `97`: the boundary policy of `point_in_shape` is written down and the 150 ms sleep is gone from `tests/test_router.cpp`; five bullets are open. `102`: a topological switching-node check is in `src/region_infer.cpp`; the audit with measured values is open.
- **What remains was stated wrongly on five items and one step, and is corrected in their sections and in [NEXT_STEPS.md](NEXT_STEPS.md):**
  - `81` (`MC9`): the options `rnd_decompose` and `parallel_endgame` exist in `include/kr/router.hpp` and have no command-line switch, and no RND timing is under `bench/sweeps/`. Remaining: the two switches, 29-board DRC and `1t == Nt` with them on, then the `4×`–`16×` timing.
  - `82` (`MC10`): Track B is a library. `conflict_sat` is used only by its own source and tests; `src/router_repair.cpp` does not call it. Remaining: wire Track B behind an option with 29-board DRC and PC evidence, and all of Track A.
  - `83` (`GPU1`) and `84` (`GPU2`): `gpu_mis` and `gpu_bga_escape` are likewise libraries with tests that no routing phase calls. Item 84's own section allows synthetic multi-BGA boards, so a synthetic Phase 2 screen does not wait for item 5.
  - `41` (Step `C10`): no ledger describes the 32 connections open on `pc/0026` (`video` 26, `StickHub` 4, `interf_u` 2).
  - Step `K2`: "congestion, largely `fb_t2q_*`" was wrong. Of the 756 open on `krt-boards/0019`, the four `fb_t2q` boards hold 90; `haasoscope_pro_max_test` holds 210, `orangecrab_ext_pll` 188, `ulx3s` 138, `glasgow_revC` 69, `rp2350_fpga_eensy_prePlane` 46, `watchy` 14 and `esp_prog` 1. The only KRT cause ledger is Step K1's, made on `krt-boards/0008`, three fixes ago.
- **Smaller wrong or stale statements** are corrected by a dated review note at the head of items `20, 88–93, 95, 108, 112, 113, 116, 117, 124` and `125`: file names that do not exist, code an item calls missing that is there, and a dependency that is still open.
- **Outside the plan.** Issue [#139](https://github.com/lfarrand/hyperroute/issues/139) closed as completed later that evening after the fixes in `#149` and `#152`. On `main` the `ci` workflow passed each of its last 100 runs; the benchmark workflow failed twice in its last 100 (2026-12-14 at `a8a4548a` and 2026-12-15 at `c76daf1b`); "Publish development dashboard" failed six times between 18:10 and 18:34 UTC on 2026-12-15 and has passed since; the planner and incremental gates last ran on `main` on 2026-12-14. The [full gate](https://github.com/lfarrand/hyperroute/actions/runs/49927949599) passed on all eight demos at `d59a3ce9` on 2026-12-16.

**Ten Parallel CLI deep-research runs (2026-12-16, processors `pro` and `pro-fast`)** asked how to improve the router, one question each: completion on the boards still open, the routing literature of 2025–2026, the autorouter landscape, signal- and power-integrity constraints, the KiCad platform and distribution, large public boards, route quality, verification, automatic configuration, and very large boards. The prompts described a deterministic grid router in general terms and named neither this project nor its author. The reports and the prompts are in [`docs/research/parallel-deep-research-2026-12-16/`](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md), as received.

**Nothing in the reports is measured on this router.** Every figure in them is the source's own, and every idea is a hypothesis for an item to test ([LITERATURE.md](LITERATURE.md) keeps the same rule). On 2026-12-16 the existence of the main sources was checked by fetching them (the three benchmark repositories, the PCBWorld paper, Topola, five of the Antmicro board repositories, the KiCad `10.0.9` and `11.0.0` release-candidate posts); their figures were not checked.

Each recommendation was then read against the code and against items `1`–`126`:

- **Twenty-three became items 127 to 149** ([Phase U](#phase-u-added-on-2026-12-16-evening-the-ten-track-research-round-items-127-to-149), a new `research round` lane, step 7). By track: completion `127–131`; evaluation and corpus `132–135`; platform and distribution `136, 137`; route quality `138, 139`; constraints `140–142`; verification `143–147`; scaling `148, 149`. Fourteen have no open dependency. The other nine have ten incoming arrows because item 137 needs both 7 and 20. Seven are measurements or audits that change no route (`127, 132, 133, 134, 138, 142, 148`); the experiments that follow them carry a kill criterion, as items 30 and 28 did.
- **One is dated.** KiCad published a release candidate of `11.0.0` and says the release follows soon. Item **136** runs the harness, the native reader and the plugin against it before it ships; the baselines stay on `10.0.9` until Lee says otherwise. He did the same night: decision 42 and item 162.
- **Already built, so no item:** DRC comparison by identity against a baseline (`violation_signature` in `tools/kicad_roundtrip.py`); a thread-sanitizer job (CI's `sanitizers`); snapshot-and-commit for independent windows (the repair overlay of the parallel endgame); sketched bundle corridors (`--guide-layer`, `--bus-corridors`); via span and stub metadata (`include/kr/via_spans.hpp`); reference-plane split, acid-trap and pair crosstalk screens (item 71).
- **Already planned, so folded into the open item:** joint selection of candidate routes in a small window (item 82, Track B); a pre-run memory and time model (item 123); fabricator profiles (item 115); "check not run" in the verdict (item 126); layout reuse (item 101); negotiable escape lanes and matching-based dense-pad escape (items 84 and 94).
- **Not taken.** Offline parameter configurators (irace, SMAC): parameter tuning is ruled out in [AGENTS.md](../AGENTS.md) without new evidence, and the reports bring none measured here. A learned routing policy in the default path: it cannot meet the determinism and proof rules as described.
- **Kept for later, not items** (what would bring each forward): Steiner potential fields for multi-terminal nets (a measured share of length or vias lost to the fixed decomposition); shared length-tuning area allocation by linear programming (a tuning failure for lack of room); bidirectional bounded-suboptimal search and static-grid jump preprocessing (a profile that shows the forward search, not the heuristic, as the cost); a reroute-verified suggestion to move one part (item 49's loop measured on a board it cannot finish); a gallery of candidate routes with their trade-offs (the plugin proven in KiCad's window, item 7); Topola as a router to watch ([OTHER_ROUTERS.md](OTHER_ROUTERS.md)).

### 2026-12-16: consolidated sprint closeout reconciliation (`main` = `713f881e`, PRs `#205`–`#258` + `#179`)

**Reconciled against `main` = `713f881e` (2026-12-16; 55 pull requests merged since `c76daf1b`, 113 PRs merged in the 13–16 December sprint).** All 126 numbered items, the Section 4 summary table, `Order of work`, Mermaid `Dependency graph`, and `Lanes` table are brought into full agreement with live `main`:
- **Plan totals (126 items):** **`78` done**, **`6` in progress (`7, 17, 81, 82, 83, 84`)**, **`41` open (`20, 41, 88–126`)**, **`1` blocked (`5`)**.
- **28 items closed `done 2026-12-16`:** `14` (`#239`), `15` (`#255`), `18` (`#212`), `42` (`#233`), `43` (`#241`), `44` (`#242`), `45` (`#234`), `46` (`#237`+`#251`), `47` (`#236`), `48` (`#244`), `49` (`#250`+`#251`), `53` (`#239`), `55` (`#223`), `61` (`#238`), `64` (`#254`), `65` (`#210`+`#217`+`#231`), `66` (`#218`+`#246`+`#251`), `67` (`#214`+`#249`), `68` (`#210`+`#222`+`#225`+`#240`), `69` (`#215`), `70` (`#224`+`#248`+`#251`), `71` (`#216`+`#227`+`#247`+`#219`), `72` (`#220`+`#221`+`#251`), `79` (`#211`+`#258`, closed short of kill bar), `80` (`#213`+`#258`, closed short of kill bar), `85` (`#207`), `86` (`#209`), and `87` (`#226`+`#258`). Item `40`'s closeout also records Step `S12` (`#252` `8d88aa04`, `M = 40M` sequential stop rule) and Step `S2` (`#179` `e11bff3e`, reopened & merged per Lee's 2026-12-16 approval).
- **5 items moved to `in progress` (joining `7`):** `17` (`W1` settled, `W2` `#208` + `W3` `#210`/`#225`/`#240` merged; `W5` awaits Lee's boards `W4`), `81` (`#228`+`#232`+`#245` merged; `4×–16×` tiled-`video` M2 timing remains), `82` (`#229` Track B CDCL/UNSAT-core merged; Track A uProf IBS/AMAC remains), `83` (`#230` Phase 1 MIS engine merged; Phase 2 RX 9070 XT kernel remains), and `84` (`#243` Phase 1 `CERT`/`GAP-LA` library merged; Phase 2 RX 9070 XT kernel awaits `W4`).
- **Latest exclusive-slot default PC records (`KiCad 10.0.9`, ordinary pages, AMD Clang `24.0.0git`):**
  - [pc/0026](../bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json) (`69c26b7`, PR `#239`): **`2,803 / 2,835`** (98.9%, `32` open, **`5/8` demos complete**: `ecc83-pp 20/20`, `complex_hierarchy 112/112`, `pic_programmer 125/125`, `multichannel_mixer 160/160` [40 off-board], `kit-dev-coldfire-xilinx_5213 534/534` [`359` vias, `251.7M` exp, `31.32 s`]; remaining opens: `video 1,432/1,458` [`26` open, `923` vias, `999.7M` exp, `75.20 s`], `StickHub 222/226` [`4` open], `interf_u 198/200` [`2` open]), **`1,461` vias**, **`1,301.8M` exp**, **`111.99 s` router time** (`113.65 s` wall), **`0/8` new KiCad `10.0.9` DRC**.
  - [krt-boards/0019](../bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json) (`69c26b7`, PR `#239`): **`3,932 / 4,688`** (83.9%, `756` open, **`10/21` complete** incl. `tigard 290/290`), **`1,711` vias**, **`3,799.4M` exp**, **`251.61 s` router time** (`257.26 s` wall), **`0/21` new KiCad `10.0.9` DRC**.
  - **Combined 29 boards:** **`6,735 / 7,523`** (89.5%, `15/29` complete, **`363.6 s` total router time** vs `1,307.4 s` in `pc/0021 + krt-boards/0014` = **`3.60×` faster**, **`0/29` new KiCad `10.0.9` DRC**), progressing through `pc/0022`/`krt-boards/0015` (`#252` `S12`), `pc/0023`/`krt-boards/0016` (`#254` `S8` `--wide-batch` default), `pc/0024`/`krt-boards/0017` (`#255` `C9` `--escape-planner` default + KiCad `10.0.9` 1 nm RoundRect QFP fix), `pc/0025`/`krt-boards/0018` (`#235` `K2` Cause #3 `+40` KRT), and `pc/0026`/`krt-boards/0019` (`#239` `C4`/`C5`).
- **Exclusive Step M2 PC qualification (PR `#258` `713f881e`, [evidence](../bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)):** `MC7` (item `79`) and `MC8` (item `80`) both missed their speed kill bars with bit-identical `.ses` output and are closed short; `main` (`90aaee99`) `--parallel-astar` earned **KEEP AS OPT-IN** (resolving **`video` `-7.52%` / `1.081×` faster** [`80.417 -> 74.369 s`, `3/3` wins; `endgame 1.42×`, `second chance 1.10×`] with `2,803/2,835` `+0` routed delta and `0/8` new DRC); and Step `C12` (item `87`, `116` KiCad `10.0.9` round-trips, `0/116` DRC, `6/6` `1t==32t` PASS) yielded `--via-renegotiate` **DROP** (`0/41` commits, `+3.08%` exp), `--pass-rollback` **PROMOTE CANDIDATE** (`+7` on `haasoscope_pro_max_test`, `0/29` regressions, `+0.14%` exp), `--prune-unroutable` **KEEP as opt-in** (`+12` net, `orangecrab -8`, `+8.01%` exp), and combined **DO NOT BUNDLE**.

### 2026-12-16: `kicad-pcb-workflow` feature-parity trawl (Phase T, items 116–126)

**Audited against `main` = `b95aeeaf` (2026-12-16; `hminhphi/kicad-pcb-workflow` `7d457ccd`, MIT licence, and companion `hminhphi/kicad-power` `12bd2987`).** Every script, skill rule, case study, and lesson (`72` lessons) in `kicad-pcb-workflow` was checked against HyperRoute's shipped modules (`docs/ARCHITECTURE.md`, `README.md`) and plan items `1`–`115`:
- Already-built or planned capabilities (DC current solver, copper-weight fallback, ground island flood-fill & stitching, starved-thermal upgrades, `--obstacle-zones`, locked incremental copper, Kelvin sense star-point policy, allow-listed pin swap, dangling/duplicate via hygiene, tapered neck-down, checkpoints/best-board rollback, courtyard/outline/parity pre-flight, connector overhang, visual renders, replayable JSON plans) and out-of-scope features (schematic drafting/ERC, Gerber/BOM/position release packs, silkscreen artwork generation, MCP server/agent skills per decision K3, personal owner defaults) were filtered out.
- **10 new candidates** become items **116 to 125** and **19 specific gaps** across existing items (`42, 45, 46, 47, 49, 52, 65, 67, 68, 71, 92, 93, 98, 102, 104, 108, 112, 115`) become item **126** under [Phase T](#phase-t-added-on-2026-12-16-kicad-pcb-workflow-feature-parity-candidates-items-116-to-126) in a new `workflow parity` lane (step 11; zero-dependency items `119, 120, 123` can run in parallel at any time). Note that `kicad-pcb-workflow` ships no `.kicad_pcb` fixture files, so every new item validates against deterministic synthetic fixtures and our 29-board benchmark corpus.

### 2026-12-16: Copperhead feature-parity trawl (Phase S, items 98–115)

**Audited against `main` = `e11bff3e` (2026-12-16; Copperhead `main` `f6a29b36` / `v0.15.1`, branch `pcb-placement` `313cc2a6` [unmerged], branch `issue-141-layout-quality` [unmerged], `copperheadhq/copperbench`, `copperheadhq/PCBGolf`, `https://copperhead.sh/`, and `https://docs.copperhead.sh/`).** Every feature in Copperhead was checked against HyperRoute's shipped modules (`docs/ARCHITECTURE.md`, `README.md`) and plan items `1`–`97`:
- Already-built capabilities (diff pairs, length/skew matching, meander `.s4p` validation, blind/buried/micro-vias, DRU keepouts, decoupling/reference-plane audits, thermal-spoke reservation, dangling-copper removal, live view, checkpoints, IPC preview, Louvain/sheet clustering) and out-of-scope features (LLM agent loops, pure schematic drafting/SPICE, BOM/Gerber project release gates, MCP/agent skills per decision K3) were filtered out.
- **17 new candidates (`N1`–`N17`)** become items **98 to 114** and **13 specific gaps** on existing items (`43, 46, 47, 54, 61, 67, 68, 71, 72, 93`) become item **115** under [Phase S](#phase-s-added-on-2026-12-16-copperhead-feature-parity-candidates-items-98-to-115) in a new `Copperhead parity` lane (step 10; zero-dependency items `105, 108, 110, 111, 112, 113, 114` can run in parallel at any time). Highest-value items identified in the trawl: **98** (poured inner-layer cost), **101** (layout reuse from a reference board), **102** (measured placement intent audit), **103** (connector edge and mating-face rules), and **112** (designer-parity route survey).

### 2026-12-16: Pre-ship follow-ups audited from PRs #1–#252 (Phase R, items 88–97)

**Audited against `main` = `8d88aa04` (2026-12-16; all 251 pull requests `#1`–`#252`, open and closed).** Every PR description's "What I would fix before it ships" / "Before shipping" section was extracted and checked line by line against live `main` (`8d88aa04`) and against existing plan items `1`–`87`:
- Already-fixed follow-ups (such as `session_copper` in `tools/incremental_check.py`, `LargePagesReport` in `include/kr/router.hpp`, `PlacerMode::Missing` legalization in `src/placer.cpp` fixed in `#251`, and removing `pcbnew` from `tools/gap_report.py`) and items already tracked in existing plan items (`1`–`87`) were filtered out.
- Remaining genuine undone follow-ups are grouped into ten costed items (**88 to 97**, [Phase R](#phase-r-added-on-2026-12-16-pre-ship-hardening-packaging-and-follow-ups-from-prs-1252-items-88-to-97)): **88** sits in step 5 ahead of **20**'s `v0.2` release tag (fixing missing IPC preview modules in `release.yml` / `tools/check_release_zip.py`, deterministic fuzzing budgets, short-version checks, and benchmark-history fields), while **89 to 97** sit in step 9 under a dedicated `pre-ship hardening` lane (with zero-dependency items **90** and **97** runnable in parallel at any time).

### 2026-12-15 (evening): Lee's settled decisions, Step S13/S14 closeouts, Wave 1 Automatic Power Planes, and clean-room items 85–87

**Reconciled against `main` = `c76daf1b` (2026-12-15; PRs #202–#204 merged, PR #205 Step S14 open).** Lee settled every pending architectural decision (`W1`, `S8`, `C9`, `S13`, `S12`, `C4`, `H3`, `M4`), dropped the obsolete KRT DRC exception in `AGENTS.md` (zero new DRC now holds across all 29 boards), prioritized **Automatic Power Planes (`items 17, 65 [zone slice], 68`)** into Wave 1, and approved adding clean-room capabilities audited from `parisxmas/fastroute` and `melihkarakelle/metalrouter`:
- **Three items closed (`done 2026-12-15`):**
  - **Item 11 (`S13`, PR #204 `c76daf1b`):** 48-run exclusive M2/M3 A/B across all 8 demos ([evidence](../bench/sweeps/2026-12-15_s13-global-route-8demos/README.md)) measured `video` `1.621×` faster at `-6` routed (`1,423/1,458`), `coldfire` `0.505×` slower / `-7` routed, and `interf_u` `0.439×` slower / `+1` routed (`0` new DRC). Default promotion closed **NO-GO**; `--global-route` stays opt-in as-is.
  - **Item 31 (`S14` + `S15`, PR #205):** 21 timed runs on `1×–16×` synthetic tiled `video` (`1,458–23,328` connections) passed `0` new KiCad 10.0.8 DRC across `17/17` boards and verified multilevel sources in [LITERATURE.md](LITERATURE.md). **Third coarse level closed NO-GO (`N` left unset):** coarse global routing stays `<= 1.371%` of router time (`9.40 s / 685.48 s` on `16×`, `99.64%` hit rate) and peak RAM stays `<= 11.21 GiB`, while `max_cells` (`60M`) coarsens the fine grid at `4×`/`8×`/`16×` (a fine-grid representation cap, not a coarse-graph limit).
  - **Item 32 (`M4`):** Lee closed without running the remaining `clang-cl` ISA / `norm()` 29-board repeats.
- **Lee's settled decisions (`2026-12-15`):**
  - **`H3` (Decision 8 closed):** 3 separate-root branches preserved as tags `archive/feature-split-router` (`52ae434e`), `archive/feature-track-pcb-routing` (`6ee752ed`), `archive/wip-items-1-2` (`e10c8842`) and deleted from `origin`.
  - **`W1` (closed in [POWER_CURRENT.md](POWER_CURRENT.md)):** opt-in `--auto-planes` + `--plane NET:LAYER`; whole-board + multi-net split inner planes + local pours; geometric/rail selection + IPC-2152 (`10 °C` default rise, native `KiCadStackup::copper_layers[i].thickness_um` with flagged `1 oz`/`0.5 oz` fallback); native `(zone ...)` with thermal reliefs / solid-connect, off-layer stubs + power vias (`--plane-share R`), and KiCad `10.0.8` zone refill + DRC verification.
  - **Approved implementations (one output-changing PR at a time):** promote `--wide-batch` to default (**`S8`**, item 64), promote `--escape-planner` to default (**`C9`**, item 15), apply the `M = 40M` sequential negotiation stop rule (**`S12`**, item 40), and fund a third bounded regional-repair candidate (**`C4` -> `C5`**, item 14).
- **Phase P priority update from Step S14 (`16×` telemetry):** `60.8%–70.6%` of `video-16x` router time sits in serial `endgame + second_chance` and the `2 GiB` scratch heuristic caps workers `16 -> 7` despite `701 MiB` paged slabs (`53K–81K` `slab_frees`), while pass-1 concurrency hits `2,968` (`8×`) and `5,936` (`16×`). Item 81 (`MC9`) is unblocked and prioritized ahead of item 83 (`GPU1`).
- **Clean-room additions from `fastroute` and `metalrouter` (Phase Q, items 85–87, plus enhancements folded into items 17, 65, 67, 68, and 79):**
  - **85 (`P5`, open):** Live browser routing viewer (`--live[=PORT]`), zero-dependency local HTTP/SSE canvas with Stop-keep-best and bit-identical output.
  - **86 (`P6`, open):** Atomic best-so-far checkpoints, signal-safe graceful `Ctrl+C`/`SIGTERM` flush, 30 s watchdog, and `--initial-session` resume.
  - **87 (`C12`, open, depends on 64):** Post-negotiation soft high-via-cost renegotiation (`2.5×` / `1.6×`) + solo-board unroutable early-skip, capped whole-net rip-up, and per-pass explosion rollback.
  - Folded into existing items: `--plane-share R` 3-level shared plane-via clustering + direct plane targeting / rippable plane vias / fixed zone-stitching equivalence / `--obstacle-zones=NET_OR_CLASS` (**17, 68**); existing-copper normalization (off-center snap, T-joint split, closed-ring guard) + edge-connector/castellated-pad outline keepout windows (**65**); `.kicad_dru` `hole_clearance`, netless-pad keepouts, `--no-neckdown-classes`, and diff-pair hold-then-release fallback (**67**); and segmented `(min,+)` horizontal prefix scan adapted to 16-lane Zen 5 AVX-512 inside `32×32` backward-heuristic tiles (**79**).

### 2026-12-15: Phase O complete & Phase P next-wave compute and scoped GPU (items 79 to 84, steps MC7–MC10, GPU1–GPU2)

**Phase O (`MC1`–`MC6`, items 73–78) is 100% done as of `main` = `76149457` (2026-12-15, 55 PRs merged in the 13–15 December sprint).** Four pull requests landed since `fe54818a`:
- **#198 (`ab7b391f`, Step K2 Cause #2):** `plan_no_terminal_pad_access()` + wide-class neck-down propagation with exclusive-slot PC records [pc/0021](../bench/history/pc/0021_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-windows_0cb3814.json) (`2,798/2,835`, `1,309` vias, `388.73 s`, `0` new DRC) and [krt-boards/0014](../bench/history/krt-boards/0014_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-krt-boards_0cb3814.json) (**`3,951/4,688`**, **`+102`** vs `krt-boards/0011`, `10/21` KRT boards complete including `tigard 290/290`, `haasoscope +28`, `rp2350 +25`, `watchy +19`, `orangecrab +7`, `no-terminal` opens cut `202 -> 41` [`-79.7%`], `0` new KiCad 10.0.8 DRC across all 29/29 boards).
- **#199 (`d22b3b3d`, Step MC6(a), item 78):** Zen 5 AVX-512 / AVX2 SoA exact-copper clearance (`src/exact_copper_simd*`) with runtime CPUID + OS `XGETBV` dispatch, `29/29` default + `2/2` `--wide-batch` SHA-256 bit-identical, `2.75×–6.35×` kernel micro-screen, merged under Lee's relaxed memory/architecture keep criterion after `#201` qualification. Together with MC6(b) `--portfolio N` (`#195`, `+40` clean connections across 11 boards), **item 78 (`MC6`) is `done 2026-12-15`**.
- **#200 (`76149457`, Step MC5, item 77):** Single-CCD `Q=8` sharded-ownership deterministic parallel A* gated behind opt-in `--parallel-astar` (default OFF, preserving `100%` SHA-256 bit-identity on default and plain `--wide-batch`, restoring `video --wide-batch` `1,420/1,458`), with `par_spin_wait` backoff, `hardware_concurrency()` cap, and safe Windows CCD pinning; `2.57×–3.23×` pure A* on `coldfire`/`video` solo `>= 100K` searches, `1.26×–1.46×` faster `endgame` on heavy `--wide-batch` boards (`#201`), `1t == 4t == 8t == 32t` deterministic, `0` new KiCad 10.0.8 DRC. **Item 77 (`MC5`) is `done 2026-12-15`**.
- **#201 (`c79bdf73`):** 210-run exclusive Step M2 qualification report for `#199` (MC6a, all 29 boards) and `#200` (MC5, 4 heavy boards) under [bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification](../bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/README.md).

**Phase P — approved by Lee on 2026-12-15 following 3-track Parallel Deep Research (items 79 to 84):**
With Phase O complete, measurements from `#200` and `#201` pinpoint the next compute bottlenecks on the 16-core / dual-96 MiB CCD Ryzen 9 9950X3D2 and define the exact boundary where scoped GPU compute (RX 9070 XT) can be re-evaluated without reviving closed item 19's killed fine-grid GPU families:
- **79 (`MC7`, open, ready now — depends on 77):** Parallel, AVX-512, and cached backward-heuristic rekey to attack the measured `29.9%–34.6%` `CoarseHeuristic (B=4)` + `FineBackwardHeuristic` serial wall left after MC5.
- **80 (`MC8`, open, ready now — depends on 75):** Two-CCD spatial job ownership (ForkGraph pattern via `GetLogicalProcessorInformationEx(RelationCache)`) for `--wide-batch` and `layer-change reroute` waves plus 8/10-lane AVX-512 neighbor candidate generation inside `RadixHeap`.
- **81 (`MC9`, open — depends on 31):** Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals (Kos/Stojilovic/Betz ICFPT 2024, RND FPGA 2026, ParaDRo fixed-tree determinism) for `4×`/`8×` tiled `video` and future multi-thousand-net boards.
- **82 (`MC10`, open — depends on 80):** AMD uProf IBS miss profile on `video` and `4×`/`8×` tiled `video`, conditional allocation-free manual AMAC state machine vs 32T SMT, and bounded deterministic CP-SAT / UNSAT-core (`SATRoute`) local conflict-zone repair (`5–20` nets) certified by HyperRoute's exact verifier.
- **83 (`GPU1`, open — depends on 31, new `scoped GPU` lane):** Strictly CPU-authoritative, GPU-advisory bulk conflict-graph corridor/track MIS assignment & candidate scoring on RX 9070 XT (`>= 2,048` candidate batches, `<= 2 s` WDDM TDR chunks, GTA/InstantGR MIS pattern), gated on Step S14's `4×–16×` tiled `video` census — never reviving item 19's 6 killed fine-grid GPU families.
- **84 (`GPU2`, open — depends on 55, `scoped GPU` lane):** CPU-authoritative, GPU-advisory batched dense BGA escape (`CERT` GLSVLSI 2026 pattern) and multi-layer assignment (`GAP-LA`) macros on RX 9070 XT for future 8–16-layer multi-BGA carrier boards (`>= 5,000` nets).

Nothing in items 79 to 84 is built, routed, or timed yet. Every item carries a hard quantitative kill criterion, `0` new KiCad 10.0.8 DRC, and `1t == Nt` determinism.

### 2026-12-14: multicore compute utilization (items 73 to 78, Phase O)

**Approved by Lee on 2026-12-14 to break HyperRoute's multicore utilization ceiling on the 16-core /
32-thread Ryzen 9 9950X3D2.** Following the 14 December landings of Step C3 (#164, item 39), Step C6
(#157, item 16), Step S5 (#184, `--wide-batch` 29-board PC record), Step M3 (#185, CCD1 main-thread
pinning sweep + `--pin-main-cpu` launcher) and Step C7 (#186, `--escape-planner` 29-board record),
Step S5 (`pc/0019` / `krt-boards/0012`) and PR #187 (`dafcb29c`, Steps S9/S10/MC1) exposed two
concrete hardware bottlenecks that cap core utilization on large boards:

1. **Default `--max-scratch-mb 2048` silently caps `video` to 4 workers** (out of 32 logical CPUs)
   because each worker allocates flat whole-board `NodeRec`/`SiteRec`/`OccMemo` arrays (`~486–637 MiB`
   per worker on `video`). Uncapping `--max-scratch-mb 24576` in PR #187 lifts `video` negotiation from
   `3.43×` (`4w`) to **`5.01×` (`8w`, meeting item 12's `>= 5×` bar)** and **`5.86×` (`16w`)**, and
   lifts apples-to-apples `video` total speedup against pinned default `32t` (`239.81 s`) from `2.86×`
   (`4w`) to **`3.31×` (`8w`)** and **`3.50×` (`16w`, clearing Step S8's `>= 3.00×` bar)** — but at the
   cost of `6.2 GiB` (`8w`), `10.4 GiB` (`16w`), and `18.0 GiB` (`32w`) Peak Private Commit, where
   `32w` regresses due to a `negotiate 1` page-fault storm (`+58%` CPU inflation).
2. **Serial post-negotiation work — led by Step C6's `layer-change reroute` — dominates `8w–16w` wall
   time.** At `8t` in PR #187, `layer-change reroute` runs serially on `ctx_[0]` and takes **`39.4%` of
   `video` router time (`28.42 s`)** and **`41.1%` of `coldfire` router time (`8.76 s`)**, holding
   Step S10 (item 13) short of its `3.0×` late-phase bar on both boards (`1.66×` / `2.43×` pre-C6;
   `1.29×` / `1.69×` full late). Beyond `layer-change reroute`, solo single-net A* searches (`endgame`
   and power nets) and default sequential routing still execute on a single core.

**Six staged items (73 to 78, Phase O, lane `MC` in [NEXT_STEPS.md](NEXT_STEPS.md)) — status at `76149457` (2026-12-15, all 6 complete):**
- **73 (`MC1`, done 2026-12-14 — #187 `7d131e35`):** unblocked `--wide-batch` worker cap and measured `1t/4t/8t/16t/32t`
  thread/memory scaling on `video` and `coldfire` (`video` `8w`/`16w` beat `4w` negotiation by `-31.6%`/`-41.5%`, PASS `>= 25%`).
- **74 (`MC2`, done 2026-12-15 — #190 `59d8b892` + #194 `842c6d68`):** parallelized `layer-change reroute` under `--wide-batch` via sparse `RepairOverlay`
  and canonical net-order commit (`100%` parallel LCR, `2.56×` at `8t` on both `video` and `coldfire`, PASS `>= 2.5×`, `1t==4t==8t==16t` identical, `0` new DRC).
- **75 (`MC3`, done 2026-12-15 — #193 `fe54818a` + #196 `2b50986d`):** hybrid `32×32` tile-paged per-worker A* scratch with zero-overhead flat dispatch and `recycle_warm()` (`KEEP`: `<= 3%` `1t` PASS on all 4 boards, `video` default `2 GiB` `4w->16w` `1.41×` / `-29.01%` `93.01 -> 66.03 s`, `2.62×` less RAM vs `24 GiB` flat, `100%` bit-identical).
- **76 (`MC4`, done 2026-12-14 — #189 `22f3de25`):** offline Read-Set TLS replay screen closed **NO-GO** (`0/3` targets met `>= 60%` survival / `>= 1.80×`; `tools/tls_replay.py` 99% coverage archived).
- **77 (`MC5`, done 2026-12-15 — #200 `76149457` + #201 `c79bdf73`):** single-CCD `Q=8` sharded-ownership deterministic parallel A* gated behind opt-in `--parallel-astar` (`2.57×–3.23×` pure A* on solo `>= 100K` searches, `1.26×–1.46×` `endgame` on heavy `--wide-batch` boards, `1t==4t==8t==32t` deterministic, `0` new DRC; default and plain `--wide-batch` 100% bit-identical).
- **78 (`MC6`, done 2026-12-15 — #195 `924e203b` + #199 `d22b3b3d` + #201 `c79bdf73`):** MC6(b) opt-in deterministic `--portfolio N` closed `+40` additional KiCad-clean connections across 11 boards (`0` new DRC, `1t==8t==16t` identical, `4.0×` over kill bar); MC6(a) Zen 5 AVX-512 / AVX2 SoA exact-copper clearance (`src/exact_copper_simd*`) merged with `29/29` default + `2/2` `--wide-batch` bit-identity and `2.75×–6.35×` kernel micro-screen under Lee's relaxed memory/architecture keep criterion.

Each item carries an explicit quantitative kill criterion measured on Lee's PC under the Step M2 timing
protocol, and preserves zero new KiCad 10.0.8 DRC and cross-platform thread-count determinism. They sit
in waves 1–3 alongside the existing speed items (decision 27).

### 2026-12-13: KRT feature parity turned into costed plan items (items 65 to 72)

**Nothing in items 65 to 72 is built, routed or timed.** This revision executes Step K3 of
[NEXT_STEPS.md](NEXT_STEPS.md) (serving decision K4 / decision 34): it audits
[KRT_PARITY.md](KRT_PARITY.md) against existing items 14–17, 42–49 and 55–64, turns every
remaining KRT feature into numbered, costed plan items (**65 to 72**, Phase N) with native board
I/O first, maps each item to representative boards from [bench/corpus/krt](../bench/corpus/krt/README.md)
and the 8 demos, and puts TopoR's 15 numbered gaps ([TOPOR_COMPARISON.md](TOPOR_COMPARISON.md))
cleanly to Lee as decision 41.

**Grounded in Step K1's KRT cause ledger (PR #154, against
[krt-boards/0008](../bench/history/krt-boards/0008_2026-12-13_pr-112-item-40-check-agreement-on-krt-boards_1e6664f.json)).**
Current `main` routes **3,643 / 4,688** connections across the 21 KRT boards with **0** new KiCad
10.0.8 DRC violations on every board, leaving **1,045** open connections across 12 boards (9 boards
complete, 0 indeterminate, 0 reverse-only, 0 cap/timeout):

| K1 cause | Opens | Share | Main culprit boards | Target items |
|---|---:|---:|---|---|
| `boxed-in` (static escape blocked) | **666** | 63.7% | `haasoscope_pro_max_test` (234), `ulx3s` (213), `orangecrab_ext_pll` (128), `glasgow_revC` (85), `rp2350_fpga_eensy_prePlane` (5), `watchy` (1) — **633 (95.0%) are BGA balls** | `66` (partial-span/in-pad vias), `55` + `70` (BGA/QFN escape parity) |
| `no-terminal` (grid / pad clearance) | **199** | 19.0% | `rp2350_fpga_eensy_prePlane` (64), `haasoscope_pro_max_test` (47), `orangecrab_ext_pll` (33), `watchy` (32), `tigard` (23) — all five ship without a `.kicad_pro`, falling back to 200/200 µm defaults | Step R4 (pad-contact interval), `65` (native I/O), `67` (custom rules, fab floors & local finer-grid recovery) |
| `fine-pitch` (other nets blocking tight SMD pads) | **80** | 7.7% | `orangecrab_ext_pll` (45), `glasgow_revC` (25), `haasoscope_pro_max_test` (5), `rp2350_fpga_eensy_prePlane` (5) | `15`, `67` (tapered neck-down / local recovery), `70` |
| `congestion` (other nets' copper) | **68** | 6.5% | `fb_t2q_fresh` (18), `fb_t2q_pairs` (18), `fb_t2q_pairs2` (11), `orangecrab_ext_pll` (8), `fb_t2q_human` (7), `rp2350_fpga_eensy_prePlane` (5), `ulx3s` (1) — **54 (79.4%) on 2-layer `fb_t2q_*` DDR3 bus** | `14`, `53`, `55` + `70` (bus corridors & ordered exits) |
| `no-blocker` (clear path not taken; starved budget) | **29** | 2.8% | `fb_t2q_human` (17), `fb_t2q_pairs2` (10), `fb_t2q_fresh` (1), `fb_t2q_pairs` (1) — 100% on `fb_t2q_*` | `39` (bounded post-cleanup budget) |
| `no-terminal` (footprint copper-graphic keepout) | **3** | 0.3% | `watchy` (`AE1-1`/`AE1-2`, 2), `esp_prog` (`U2-2`, 1 — the sole open blocking 46/46) | `65` (native footprint copper ownership), `67` |
| *Secondary lens: power/ground rails on plane-designed boards* | *249* | *23.8%* | `haasoscope_pro_max_test` (80), `orangecrab_ext_pll` (76), `glasgow_revC` (39), `ulx3s` (29), `rp2350_fpga_eensy_prePlane` (21), `watchy` (4); only `flat_hierarchy` and `sonde_u` ship copper pour zones (`GND`, both 100% routed) | `17` + `68` (native pours, split planes, thermal reliefs & stitching) |

**What existing items already cover vs what Phase N adds.**
- Already numbered before Step K3: **15** (fine-pitch QFP escape), **16** (post-route via reduction,
  pull-tight, parallel spacing and final-copper audit metrics), **17** (current-driven widths and
  pour decisions), **42–49** and **61** (placement with thermals, decision K2 / decision 40),
  **55** (directional escape lanes and ordered bus fan-outs), **56–60** (native pair/stackup I/O,
  coupled differential pairs and paired vias, delay/skew reporting, offline meander validation,
  local skew tuning), **62** (pad-open explanation) and **63** (KiCad route preview).
- Added in Phase N (**65–72**): **65** full native `.kicad_pcb` / `.kicad_pro` / `.kicad_dru` board
  I/O (building on 56; KiCad 6/8/9/10 formats already present in `bench/corpus/krt/`), **66**
  blind/buried/micro-via spans, via-in-pad and drill-pair/backdrill rules, **67** full KiCad
  `.kicad_dru` precedence, rule areas, exact-shape mask/user keepouts, per-layer costs/restrictions,
  `--keep-away`, Kelvin sense and disclosed recovery ladder, **68** native copper pours, split
  planes, thermal reliefs, stitching lattices and return vias, **69** single-ended length matching
  and bus/group delay matching, **70** full BGA/QFN escape parity, `--bus` corridors, guide
  polylines and native pin/target swaps, **71** stackup impedance solver, whole-board SI/hygiene
  audits, teardrops and single verdict / improvement gate, and **72** whole-board orchestrator,
  declarative JSON routing plans and IPC plugin parity tabs.
- Kept out of Phase N: KRT's `awx/route_bus.py` CP-SAT solver (minutes for 51 nets and
  non-deterministic across machines, per `KRT_PARITY.md`), placement and capacitor relocation
  (items 42–49 and 61, decision K2), and agent skills / 2D–3D renders and movies (decision K3).
- **Where they sit in the order.** Step 9: after speed, completeness, v0.2 and items 55–60
  (decisions 27 and 34), and before placement with thermals (step 10, decision 40). No existing
  item (1–64) moves or changes its dependencies.

### 2026-11-23: placement, with thermals (items 42 to 49)

**Nothing in this section is built, measured or simulated.** It records what Lee asked for on
2026-11-23, what he decided the same morning, the answer he was given to one question, and how
that becomes items. The session that wrote it built and ran nothing but the tests of the plan
itself (section 6).

**What Lee asked for** (08:36 UTC, restated): an option for HyperRoute to place components
automatically in their optimum location, taking several things into account together: signal
integrity for high-speed links, and the heat of each device and its effect on its neighbours
(his example: an inductor heats up, the heat spreads to the capacitors beside it, and they
derate). The idea is to shorten traces by packing parts closely while taking thermals into
account. Thermal modelling of components and of traces is required: a high-current trace must
be wider on thin copper and may be narrower on thick copper. He asked whether the finite
element method can be used.

**What he decided** (08:41 to 08:59 UTC; decisions 35 to 40 have his words):
- Parts off the board are placed from scratch; parts within the outline count as placed and
  are not moved by default; an option allows a full placement from scratch (decision 35).
- One general solution for power stages and for dense digital boards, the character inferred at
  run time, per region and per net and not per board (decision 36).
- The objective is weighted wirelength with hard constraints, in place of "absolute minimum
  trace length by maximum packing" (decision 37).
- Current and power are not typed in: ratings come from each part's datasheet, and the likely
  run-time current and power are inferred from how the parts are arranged. The lookup is made
  inside the run, from pcbparts.dev and Zenode, and what is found is cached so that a later
  run makes no call for it (decision 38).
- There is no measured board (a thermal camera) to calibrate a thermal model against
  (decision 39).

**The answer on the finite element method: yes for the physics, not as a full solve for each
candidate placement.** It is our reading, not a result.
- Steady heating of a board is linear heat conduction with a loss at the surfaces. A board is
  a thin laminate, so the usual model has each copper layer as a conducting sheet (conductivity
  times thickness), the layers joined through the dielectric and by vias, and a film
  coefficient on each face. That is a sparse symmetric positive-definite system.
- Current flow in copper is the same kind of equation. Solve for voltage, take the heat from
  the current density, feed it to the thermal solve, correct the copper's resistance for
  temperature, and repeat. Copper thickness enters as conductivity times thickness, so "wider
  on thin copper, narrower on thick" comes out of the model, and necks, vias and pours are
  covered. This is also the check item 17 lists as not decided ("how copper on a pour is
  checked against current").
- On a regular grid, linear finite elements and finite volumes give nearly the same stencil,
  and the router already has a grid. A mesh that follows the copper is what a full finite
  element method adds; whether it is needed is for item 45 to measure.
- A placer scores very many candidates. Because the problem is linear, the temperature is the
  sum of each source's response, so the response to one unit source can be computed once and
  superposed; on a uniform board that is one convolution, the machinery analytical placers
  already use for their density term. The full solve then corrects it at intervals.

**What is not known, and bounds every item below.**
- **Copper is not known at placement time.** Copper conducts heat far better than the laminate
  (figures to be taken from primary sources by item 45; none was read for this), so where the
  heat goes depends on planes and pours that exist only after routing. Hence a loop: place,
  route, verify, adjust (item 49).
- **No measurement means no validation** (decision 39). A solver can be shown to solve its
  equations; whether those equations and their surface loss describe a real board cannot be
  shown without one. Every temperature these items report is a simulation with stated
  assumptions, useful for ranking one placement against another and not for a pass against a
  part's rated limit.
- **The part data is the larger burden** (decision 38): what is in a datasheet's tables can be
  read; what depends on firmware, on what is plugged in, or on a switching frequency cannot be
  inferred from the netlist alone. Upper bounds are the reliable part.
- **What a DSN cannot carry.** Courtyards, locks, part fields and the stackup's copper
  thickness are not in the router's input, and a moved part has to be written back. Lee chose a
  `.kicad_pcb` reader and writer for that the same day, in another session (pull request #83,
  open when this was written: its decision 34 and its page `docs/KRT_PARITY.md`, where he also
  said that placement is "for a future phase"). Item 42 does not build a second one.

**Prior work found** (a web search on 2026-11-23: abstracts and project pages, no paper read in
full; [LITERATURE.md](LITERATURE.md), "Placement and board thermals").
- Cypress (ISPD 2025, Cornell and NVIDIA): analytical PCB placement on a GPU, built on
  DREAMPlace, with an open benchmark suite. Its figures are its authors', on their boards. No
  thermal term was seen in what was read.
- Two older sources sum precomputed thermal responses during placement (a journal paper and a
  US patent); one recent chiplet paper replaces the thermal simulator by a surrogate inside the
  placement loop. A different field in each case, the same pattern.
- KiCad Routing Tools places parts (annealing over several seeds, the best judged by a fast
  route), as pull request #83's page describes it; its source was not read for this.

**How it becomes items.** Eight, in the order they can be built: what placement reads and
writes (42); the part data (43) and the currents and powers inferred from it (44); a thermal
and DC solver verified without hardware (45); the placer (46); the regions and their weights
(47); the thermal term (48); and the loop that closes over real copper (49). Items 43, 45 and
46 can be worked side by side once item 42 has merged.

**Where they sit in the order.** Last: after the gap is closed and after the release. Lee
settled it the same day: placement is left queued until everything else in the plan is
finished (decision 40). Nothing among items 1 to 41 moves.

**One earlier finding is reopened.** The third literature round set the hypergraph
partitioners aside for routing: dividing a netlist "decides something when the parts are still
to be placed. Ours are placed" ([LITERATURE.md](LITERATURE.md), "Does not fit"). That still
holds for the router. With placement in scope, clustering the netlist has a use of its own
(item 47). The page's readings of Mt-KaHyPar's dependencies and of PaToH's licence still stand.

### 2026-11-22: the completeness gaps, cause by cause

Lee, 2026-11-22: "interf_u is 198/200, StickHub is 224/226, multichannel_mixer-unrouted is
160/200, kit-dev-coldfire-xilinx_5213 is 516/534 and video is 1347/1458. It would be good to
work on a plan to get these to 100% routed", with a graph of the dependencies as before. This
section is the evidence; the items are phase K of section 4 (36 to 41) and the two that were
already there (14 and 15).

**How it was obtained.** `main` at `a29d38c` (the default routing of `9ecbdb9`, with item 11
merged, is byte-identical on interf_u and StickHub, which were compared, and on all 8 by item
11's own record), a 2-core cloud machine shared with other
sessions, KiCad 10.0.8, `tools/bench.py --demos --explain-unrouted`, each open connection then
classified from the router's report, KiCad's DRC report and the board file. The raw files, the
scripts and a README with the tables per board are in
[bench/sweeps/2026-11-22_completeness-gaps](../bench/sweeps/2026-11-22_completeness-gaps/README.md).
No time in it is a measurement of speed. **Lee's five counts are confirmed** by KiCad's count on
this run (they are record `pc/0003`'s): 198/200, 224/226, 160/200, 516/534, 1347/1458, 0 new DRC
violations on each.

**The 173 open connections, by cause.** "Shown" means the count follows from a flag or a figure
in those files; "inferred" means it rests on a rule of thumb that an item has still to test.

| cause | interf_u | StickHub | multichannel | coldfire | video | all | shown or inferred | closed by |
|---|---|---|---|---|---|---|---|---|
| a pad off the board | | | 40 | | | 40 | shown: KiCad's geometry, 44 pads wholly outside, none straddling; every one of the 40 has such a pad | item 36 (Lee's rule: not counted) |
| lost by the DSN reader | | | | 1 | | 1 | shown: the reader's warning, no wire in the session, KiCad counts it open | item 37 |
| a clear path exists, the last passes had no budget | | | | 1 | 10 | 11 | shown: the router's search after the run finds a path with no conflict; the budgeted phases ran short or not at all | item 39 |
| the path itself is clear, the reverse conflict count refuses it | | | | 6 | 29 | 35 | shown as a state; which test is right is not known | item 40 |
| fine-pitch pad, blocked by other nets' copper | | | | 10 | 71 | 81 | the block is shown; "it needs an escape" is inferred, and shown on coldfire by the planner | items 29 and 15 |
| congestion beside a dense part, one to three nets in the way | 2 | 2 | | | 1 | 5 | the block is shown; that a joint solution exists is shown for interf_u (three clean routers) and inferred for StickHub | item 14 |
| boxed in by fixed obstacles; no legal grid terminal; a time or iteration limit | | | | | | 0 | shown: no pad is reported so on any of the five | |
| **open** | **2** | **2** | **40** | **18** | **111** | **173** | | |

The rows of the router's report are pads, and KiCad counts connections; they agree on every
board but coldfire, where the reader's lost net is KiCad's 18th.

**Board by board.**
- **multichannel_mixer: complete by Lee's rule.** All 40 are connections to the 19 parts placed
  outside the outline. Decision 30 settles it; item 36 makes every count say 160/160 with the
  40 named beside it. The plan's earlier line ("the 40 are parts outside the outline") was
  right and had not been checked pad by pad; it now is. Freerouting's 200/200 and fastroute's
  165/200 there are copper run off the board, with 73 and 64 new violations.
- **interf_u: closable (198 to 200).** Both connections end on the PGA, U9 (/MA10 at C9, with
  81 conflicting cells against /OE-, GND and /MA0; /DONE at L11, with 7 against /SEL_LPT and
  /PC-A2). Each routes alone on the empty board. fastroute, Freerouting and pcb-routing all
  reach 200/200 with no new violation (record 0013), so a clean complete routing exists.
  **A negative result, kept:** routing the two nets first and fixing them, then the rest, gives
  192/200. The nets round the PGA have to move together, which is item 14 and not an ordering.
  Item 11's `--global-route` loses 9 here (189/200) and is not the way.
- **StickHub: probably closable (224 to 226), not shown.** Both connections are +1V8 at one
  corner of the 48-pin QFP, U1: pad 28 and the capacitor C13 beside it, cut off by one route of
  +3.3V (6 cells). The designer's own board makes both with tracks and passes KiCad's DRC with
  no violation, so a legal layout of that corner exists at the board's rules; whether it exists
  on our grid with our 10 µm margin is not shown. pcb-routing (clean), fastroute and KiCad
  Routing Tools all stop at 225/226 and nobody reaches 226; which connection each leaves was
  not kept. **Negative, kept:** +1V8 routed first and fixed gives 222/226 and boxes in +3.3V's
  pad 26 and C5, with 13 solder-mask bridges under the board's logo; `--escape-planner` and a
  larger budget change nothing here. Item 14, then item 15's "parts with fewer pins".
- **coldfire: closable to 533, the last one not shown.** 1 is the reader (item 37). 1 has a
  clear path and is routed when the last pass is given budget (item 39: 517/534, 0 new DRC,
  shown in a local build). The other 16 are pins of the two 0.5 mm QFPs (15 on U102, 1 on
  U301), 6 of them stopped only by the reverse count (item 40). With `--escape-planner` the
  board routes 532/534 with 0 new DRC (shown today): what is left is the reader's net and
  /DDAT2 at U102-83, a "reverse only" pad. The planner costs 119 vias (297 to 416) and 49.6% more
  routing expansions (287.9M against 192.5M, the totals `pc/0003` and item 29 use; these runs
  had `--explain-unrouted`, whose searches after routing bring the totals to 288.4M against
  199.9M); that is item 15's and decision 4's to settle.
  pcb-routing's 527 with options outside its defaults and KRT's 534 with 842 violations show
  nothing about the last one.
- **video: the largest gap, and 100% is not shown to be reachable.** 101 of the 111 are pins
  of five fine-pitch QFPs (U24 29, U22 27, U11 17, U23 15, U10 13 pads open, 0.5 and 0.65 mm
  pitch): 71 blocked by other nets' copper, 22 stopped only by the reverse count, 8 with a
  clear path. In all, 10 have a clear path and no budget (item 39: on this board rip-up repair
  and the second chance after clean-up run no search at all) and 29 are stopped only by the
  reverse count (item 40). Only 1 is plain congestion. No router routes video
  completely and cleanly: fastroute's 1458/1458 has 199 or more violations, AutoRoute's 1348
  has 184, and the others do not finish. The designer's board is complete and clean, but 218 of
  its connections are made by its GND and +5V planes, which the benchmark strips. **With
  `--escape-planner` video routes 1365/1458, 0 new DRC** (shown today, at the third attempt:
  two runs were killed for memory on the shared cloud machine): 18 more, for 1044 vias against
  707 and 100.5% more routing expansions (1,433.8M against 715.0M, the totals `pc/0003` and
  item 29 use; with `--explain-unrouted`'s searches after routing, 1,592M against 806M). Of
  the 93 pads then open, 59 are stopped
  only by the reverse count, 28 by copper, and 6 have a clear path; repair and the second
  chance after clean-up still run no search. So the planner alone does not close video, and
  with it on, item 40's class is the largest.

**What the designers' own boards show** (the demos as they ship, KiCad's DRC): interf_u,
StickHub, coldfire and video are complete, and all but interf_u have no violation (it has 3:
two starved thermals and one edge clearance). With their pours unfilled, 3, 33, 112 and 218 of
their connections are open: the designers used planes for those. Routing with the pours kept
(`--keep-pours`) is not an easier measure for us today: coldfire 444/478, StickHub 97/128,
interf_u 141/164 with 4 new starved-thermal violations. That is item 17's ground and stays
there (decision 31).

**What changes in the plan.**
- Six items are added, 36 to 41. Items 36 and 37 start at once; item 38 follows them.
- **Item 14 no longer waits for item 24, and waits for item 39.** What it needed from the
  study, the causes on its two boards, is in the table above; a region rip-up on video needs a
  repair that runs.
- **Item 15 no longer waits for items 11 and 24, and waits for items 37 and 40.** Item 11 is
  merged as an option and loses connections on three boards (interf_u 9, video 5, coldfire 1),
  so the planner is not built on it; video's misses are grouped above; and the planner should
  be judged on a router whose two conflict tests agree, since 28 of the 35 "reverse only" pads
  are the fine-pitch pads it exists for.
- **Item 24 stays open with less to do:** multichannel's 40 and video's groups are done here.
  What is left is the comparison with another router's routes (interf_u's two, StickHub's last
  one, the vias), and item 16 still waits for it.
- Decisions 30 to 33 are new; 30 is settled by Lee.
- **Nothing is promised that the evidence does not carry.** The bars: multichannel 160/160
  (item 36); coldfire 517 (item 37), 518 (item 39), 534 (item 15); interf_u 200 and StickHub
  226 (item 14); video as far as each class closes, and 1458 only if item 41 finds a route for
  every connection.

### 2026-11-21, night: two pull requests outside the items (#56 and #58)

Another agent (Google Antigravity, working on Lee's PC) landed two pull requests of speed-ups that
keep every session byte for byte. #56 claimed item 33's count 1 and carried four other changes;
#58 claimed no item. Each was reviewed against its base on all 8 demos and the two synthetic rule
boards (identical sessions and expansions), and #58 has a self-check and tests added in review.
This section is where the plan accounts for them, since no item does.

| pull request | what it changed | whose files (lanes of section 4) | what the items inherit |
|---|---|---|---|
| #56 | the cost test before the legality tests (item 33, count 1); a 1-byte bound on the hops since a via; a 16-byte node record; the radix heap's lookup; box rejects in the exact checks and in `segments_intersect` | search; and `src/geometry.cpp`, `src/obstacles.hpp`, which the grid lane uses | item 33's count 1 is built; items 9, 11 and 30 work in a loop that has changed |
| #58 | one 4-byte static word per cell; 2D occupancy maps for the via check; stamp tables; conflict counts and a box kept per net; a loop of its own for default-class nets; `segment_closer_than` | grid; cores and negotiation (`stamp_net`); after negotiation (endgame, clean-up, repair); search | notes at the head of items 9, 10, 13, 14, 27 and 34 |

- **Measured on Lee's PC by the agent that wrote them** (three interleaved rounds, all 8 demos,
  the PC in use, Clang 23.1.6 and not the MSVC build the project ships): #56 1.26x to 3.34x, 1.41x
  on the sum of the medians; #58 1.16x to 1.41x, 1.18x on the sum. `bench/sweeps/2026-11-21_astar-hot-path-ab/`
  and `bench/sweeps/2026-11-21_grid-via-stamp-ab/`. Neither is a benchmark record: item 35 is
  still first, and still not started.
- **What it does to the order of work:** nothing is reordered, added or dropped. Every open item
  that works in a file these touched merges round them; the six notes say what changed under each.
- **What it costs:** the lanes no longer say who changed what. Two pull requests crossed four
  lanes without a claim, which `AGENTS.md`, "Working side by side", asks sessions not to do. It
  was done on Lee's word and reviewed after; a third should take an item or say in the plan
  which lanes it will cross before it starts.
- **Found on the way, not fixed:** `segments_intersect` can answer differently when a segment's
  ends are named in the other order (STATUS.md, "Findings to keep"). The weekly gates have not
  run on `main` since #56.

### 2026-11-21, evening: speed on the PC first (a forced revision)

The handover was run again. Lee asked for the plan to be revised whatever was found, and gave
one priority, in his words: **"Speed on the PC"** (decision 27). The collation behind this
revision is in the project as `claude/COLLATION-20261121.md`; its counts are in section 6.

**What the day's work established.** Speed is measured on the PC and nowhere else (decision
24), and benchmark records are made there. Nothing has been timed there since the first sweep
of 2026-11-20. Count 1 of item 33 says about three quarters of the A* loop's legality tests
could be skipped with no change of output; it is not built.

**New findings.** "Read" and "run" as in the tables below.

| # | finding | how obtained | goes to |
|---|---|---|---|
| J1 | **The first benchmark record on the PC is in no item, and every change of output waits for it.** `AGENTS.md` says no record is made in the cloud, that `tools/bench_history.py` cannot yet file a PC record as a series of its own, and that a pull request that moves the gate's baselines cannot land until the pull request that files the first PC record has. No item owned that pull request: items 9, 10, 11, 12, 14, 28 and step 2 of item 27 were all blocked by work nobody could take. | read (`AGENTS.md`; a search of this file for the record found decision 24 only) | item 35 |
| J2 | No interleaved A/B harness runs on Windows. The one there is (`bench/sweeps/2026-11-20_micro-ab/ab.py`) reads `/proc` and uses `resource`. Every verdict on the PC needs three interleaved runs per variant on all 8 demos, so each speed item would write its own. | read (the script) | item 35 |
| J3 | Five measurements Lee asked to be repeated on the PC are in no item: the instruction-set test (`/arch:AVX2`, `/arch:AVX512`), clang-cl against MSVC, the hoisting patch of #44, the gain of #42's `norm()` change, and video's determinism check at 1 thread against all cores. They were on the project's status page only. | read (the project's status page of 15:35 UTC; a search of this file) | item 32 (four), item 35 (the determinism check) |
| J4 | How the other routers are run on the PC is open in `AGENTS.md` and was in no decision row here. A PC record with the other routers in it cannot be made until it is answered. | read | decision 28 |
| J5 | "Whoever takes item 13 reads the fourth literature round first" was on the status page's table and not in item 13. | read | item 13 |
| J6 | Items 27 and 13 still asked for timings "on the VM", and item 27's sweep for "three boards" and "when Lee is not using the PC". Decision 24 replaced all three. Item 9's bar in absolute terms was of the figures before item 23. | read (a search of the open items for such lines) | items 9, 13, 27 |
| J7 | The plan's history loses nothing: every finding, every bullet of section 5 and every item section of its 35 revisions is in today's file, and the bullets deleted on the way were each rewritten in the same pull request. | run (a script over `git log --follow` of this file) | section 6 |
| J8 | Seven ideas of [LITERATURE.md](LITERATURE.md) were taken up by no revision of this plan. Four are taken in below as candidates or notes, each a hypothesis; three are kept for later (section 5). None is measured here. | read (the page's ranked lists and its "What we would do" sections against this file) | items 9, 13, 28; section 5 |

**What the priority does to the order.** Section 4 has the list.
- **Item 35 is first.** It is the baseline every later figure is read against, the harness every
  verdict is made with, and the pull request that lets a change of output land (J1, J2).
- **Moved forward:** item 33's reordering of the loop's tests (exact, a few lines, about three
  quarters of the legality tests); item 32, with the four re-measurements added to it; item 34
  (large pages), which now goes ahead of item 10 in the grid lane; item 9, which is free to start
  since items 22 and 23 are done and lowers expansions on any machine; item 30 (integer costs),
  from "after the gap is closed" to the wave after item 9.
- **Moved back:** items 24 and 29, the study and the measurement that items 14, 15 and 16 wait
  for, are still free to start but are taken after the speed items when sessions are short.
  **What that costs:** the 177 unrouted connections wait longer, and items 14 and 15 with them.
  Item 10 gives way to item 34 in its lane.
- **Against an earlier word of Lee's:** on 2026-11-19 and 2026-11-20 he asked for speed and
  completeness together (the next ten; decision 18's bar holds both). This revision keeps the
  bar and reorders the work towards speed. It reverses no decision recorded as settled, and it
  is his to confirm by merging. Decision 16 (the cores first) stands and agrees with it.
- **Decision 11 gives way further.** Its working assumption put item 10 (high clearance) before
  items 11 to 13; on 2026-11-20 the cores (12 and 13) went ahead of it, and this revision puts
  item 9 and item 34 ahead of it too. **What that costs:** boards with wide and high-clearance
  classes, which is what Lee's own boards are, stay slow for longer. Decision 11 was a working
  assumption, not a settled row; it is named here so that the merge confirms the change.
- **Not moved:** item 28 still follows item 12 (decision 21).

**Recovered, and where each went.** From the status pages and older plans: eight entries that
were open and in no item (J1 to J5; the restating of the bars set on the VM, now item 35's last
step; the far-off track's tables, section 5). From the literature page: one reading note lost
from the plan (J5) and seven entries never taken up (J8). The tables are in the collation.

### 2026-11-21: the fourth literature round: two measurement items and one small one

Lee asked for research into speed techniques not considered before; it is
[LITERATURE.md](LITERATURE.md), "Fourth round" (pull request #47). It found no technique that is
both new to the plan and measured on a router like ours. It did leave things that are cheap to
measure and in no item, and on 2026-11-21 Lee asked for them to be made items: **item 32**,
two experiments on the PC that change the build and not the routes; **item 33**, three counts
that say whether an idea is worth building; and **item 34**, large pages for the grid's arrays,
which needs source code and so is an item of its own (one pull request per item) in the grid
lane.

- Nothing is reordered and no dependency changes. Items 32 and 33 can start at once and neither
  holds up another: they are measurements, each in a session of its own. Item 33's counters are
  source code in the search's file, so it is in the search lane, beside item 9. Item 34 goes
  second in the grid lane, after item 10.
- One part is evidence already: count 1 of item 33 was built and counted the same day on all 8
  demos, in pull request #50 (72.7 to 76.9% of the A* loop's legality tests skippable, none
  wrongly). The rest is not evidence yet (counts 2 and 3 of item 33, items 32 and 34): every
  figure behind it is another program's, named in the literature page.
- The literature section they rest on came in with pull request #47, which merged before this
  did.
- Item 33's counts are in expansions and tests, the same on any machine, so the VM gives them.
  Item 32's are times, so they are the PC's (AGENTS.md, "Speed is measured on Lee's PC";
  decision 24).
- Each item ends in a line for the plan: keep and build, or not kept, with the figures.

### 2026-11-21: two candidates from the third literature round become items

Lee supplied five notes on search, hierarchy and partitioning; they were set against the plan and
the code in [LITERATURE.md](LITERATURE.md), "Third round" (pull request #43). Two things in them
were in no item, and on 2026-11-21 Lee asked for both to be added: **item 30**, integer
(fixed-point) search costs, and **item 31**, multilevel routing above a size threshold.

- Nothing is reordered and no existing dependency changes. Both are placed after the gap is
  closed: neither is needed for the bar of decision 18, which is on today's eight boards.
- Neither was built or measured. Item 30 is our inference from item 8's result; item 31's
  account of multilevel routing comes from an unverified note, and no paper was read for it.
  Each item's first step is therefore a measurement that can end the item.
- **A rule Lee set with item 31:** larger boards will be routed than the demos, so the size of
  today's sample boards is not a reason to rule a technique out. The third round first listed
  multilevel routing as not fitting on that ground and was corrected.
- Item 31 changes one thing now: item 11 is asked to build its coarse stage so that it can be
  applied to its own output (a bullet in item 11's **Do**). That costs item 11 little and saves
  a rewrite.

### 2026-11-20: the gap to the other routers, and the plan to close it

Lee asked how far HyperRoute is from the other routers in speed and completeness, and for a plan
that closes the gap and passes them, with Opus 5.5 implementing in several sessions at once. While
it was written he added three requirements, taken up below: use the cores, let an idle core take
work from the others, and never repeat a search already done.

**Demo gap at default settings (17 December 2026, item 41).**
KiCad 10.0.9 counts 2,805 of 2,835 connections in `pc/0027`.
The [pad list](../bench/sweeps/2026-12-17_c10-final-access/demo_pads.csv) gives all 30 open connections.

| Board | Connections | Open |
|---|---:|---:|
| video | 1,434/1,458 | 24 |
| StickHub | 222/226 | 4 |
| interf_u | 198/200 | 2 |
| Other five demos | 951/951 | 0 |

**The gap, from record 0013** (2026-11-19, 2-core VM, each router alone, 1200 s cap, the others at
their defaults; one run each). "Clean" means no new DRC violation.

| board | HyperRoute | most routed by another router | fastest other router that routes at least as many as we do | what closes it |
|---|---|---|---|---|
| ecc83-pp | 20/20, 0.04 s | 20/20 | AutoRoute 0.01 s, clean | nothing to close |
| complex_hierarchy | 112/112, 1.3 s | 112/112 | pcb-routing 5.5 s, clean | ahead |
| pic_programmer | 125/125, 4.4 s | 125/125 | **fastroute 0.54 s, clean** | item 28 |
| multichannel | 160/200, 2.6 s | Freerouting 200/200, 73 violations | KRT 25 s, 421 violations; clean: pcb-routing 123 s | item 24 says whether the 40 are routable |
| StickHub | 224/226, 8.2 s | pcb-routing, fastroute and KRT 225/226; only pcb-routing clean | fastroute 174 s, 108 violations | items 24, 14 |
| interf_u | 194/200, 26.3 s | **200/200 clean: fastroute, Freerouting, pcb-routing** | AutoRoute 12.3 s, 198 routed, 25 violations; **clean: fastroute 22.8 s, 200/200** | items 24, 14; 23, 9 |
| coldfire | 516/534, 254 s | KRT 534/534, 842 violations; pcb-routing 527 clean with options outside its defaults | pcb-routing 497 s (those options) | items 24, 29, 14, 15; 23, 9, 13 |
| video | 1347/1458, 694 s | fastroute 1458/1458, 199+ violations | AutoRoute 278 s, 1348 routed, 184 violations | items 24, 11, 15; 23, 9, 27, 12, 13 |
| all 8 | 2698/2875, 991 s, 8 boards clean | fastroute 2818, 4 boards clean | AutoRoute 622 s, 2459 routed, 1 board clean | |
| all 8, with `--escape-planner` (item 29, `pc/0008`, `9557422`) | 2737/2835 against 2703 without it, all 8 clean; coldfire 533/534, video 1365/1458; median video wall time 399.39 s against 186.12 s | as above | as above | item 15 |

What it comes to:
- **We are the only router clean on all 8 boards**, and second in total time.
- **Completeness: 177 unrouted.** video 111, multichannel 40, coldfire 18, interf_u 6, StickHub 2.
  Only 7 of them (interf_u and StickHub) are routed by a clean router at its defaults.
- **Speed: three boards lost.** To a clean router: pic_programmer by 8x and interf_u by 1.15x,
  both to fastroute. To a router that leaves violations: interf_u by 2.1x and video by 2.5x, both
  to AutoRoute. Against our own phase C targets (video 300 s, coldfire 100 s, interf_u 15 s):
  2.3x, 2.5x and 1.75x to find.
- **The phase C targets do not pass AutoRoute's raw times** on video (278 s against a target of
  300 s) or interf_u (12.3 s against 15 s). Those targets are for two cores. Passing a router
  that does not check its clearances, on time alone, is left to the cores (items 27, 12 and 13)
  and is not promised by any item's **Done when**. How many threads AutoRoute used was not
  looked at.
- The bar this plan works to is decision 18.

**A correction to the answer Lee was given on 2026-11-20.** It said negotiation looked like a
fixed number of passes and that stopping early would be the cheapest gain. Read in
`src/router_negotiate.cpp` the same day, that is wrong: a pass re-routes only the nets still in
conflict, and the loop stops when none is left, after `stall_iterations` (6) passes without fewer
conflicts, or at `max_iterations` (40). pic_programmer takes 17 passes because nets are still in
conflict after each of the first 16. The gap on that board is slow convergence, not a schedule:
item 28.

**New findings.** "Read" and "run" as in the table of 2026-11-19 below.

| # | finding | how obtained | goes to |
|---|---|---|---|
| H1 | Negotiation is 92% of pic_programmer's expansions (5,499,887 of 5,975,912, in 17 passes) and 87% of StickHub's, which runs to the 40-pass limit. On interf_u, coldfire and video the last pass expands about as much as the first or more (interf_u 926,437 then 1,168,259; video 26,246,186 then 35,090,994): conflicts are not falling when negotiation stops. | read (record 0013's `phases`) | item 28; items 11, 12 |
| H2 | Threads exist only inside one batch of a negotiation pass. Each batch creates its threads and joins them; within a batch they take nets from one shared counter, so an idle thread already takes the next net, but a batch averages 1.43 nets on video, the pass waits for a batch's slowest net before forming the next, and a net that fails in its clip is redone alone. Everything after negotiation runs on one thread. | read (`run_batch`, `route_pass`) | item 27; items 12, 13 |
| H3 | About 13% of video's expansions can run beside anything today: negotiation is 53% of the total and 24% of that is in batches of two or more nets. So no number of cores can give video more than about 1.15x as the router stands. Item 22 measured 660.8 s at 1 thread and 664.6 s at 2. | our arithmetic from item 22's figures | decision 19; items 27, 12, 13 |
| H4 | Lee's PC can be measured from a session: 16 cores, 32 threads (decision 2). The blocker recorded since item 3 is gone if the implementing session has the same tool. | run (one read-only query on the PC) | items 22, 27 |
| H5 | The escape planner's 2725/2875 is record 0007's, from before items 1, 6 and 8, and has not been run since. The weekly planner gate covers coldfire only. | read (the history) | item 29 |
| H6 | The report's `phases` rows hold seconds, expansions, searches and batches, but not the nets re-routed in a pass or the conflicts left after it. Item 12 says the harness records conflicts per pass; it is in the log line only. | read (record 0013; `negotiate`) | items 12, 28 |
| H8 | **Measured on Lee's PC (16 cores, 32 threads), one run per count, the PC in use:** the thread count changes nothing that can be told from the spread between runs. coldfire: 126.7 s to 156.1 s over eight runs at 1 to 32 threads, with 8 threads both the slowest and the fastest. video: 420.2 s at 1 thread, 338.1 s to 361.2 s at 2 to 32 (1.16x to 1.24x). interf_u: 14.2 s to 19.5 s. Expansions, routed counts and DRC equal the VM's on every row; the sessions are the same at 1 thread and all cores on interf_u and coldfire. | run ([PERFORMANCE.md](PERFORMANCE.md), "On Lee's PC") | decision 19; items 27, 12, 13 |
| H9 | Phases that run on one thread moved by up to 30% from run to run on the PC (coldfire's second chance: 30.6 s and 40.2 s). One run per count cannot show an effect under about 20%. | run (the same sweep, and coldfire run again in the opposite order) | item 27, step 3 |
| H7 | Item 24 was started on 2026-11-19 and stopped at a usage limit: a tool on one branch, results on another, no pull request, the raw data gone. The plan's table says `open` and did not mention it. | read (branch list; the status notes) | item 24 |

**What Lee added on 2026-11-20, and where it goes.**
- *Use the cores.* Decision 16 is reversed. Items 27, 12 and 13 form a lane of their own and are
  taken first when sessions are short. Decision 19 proposes a bar.
- *An idle core takes work from the others.* Item 27: one pool for the whole run, with work
  stealing, and nets started as soon as what they depend on is done instead of batch by batch.
  Stealing alone changes little while a batch holds 1.43 nets (H2): the work has to be offered
  first, which is the second step of item 27 and items 12 and 13.
- *Never repeat a search already done.* Item 23 already planned a memo of failed searches. It now
  keys every search by a hash of its identity and counts repeated successful searches as well.

**What that does to the order.** The source work is five lanes that share no file, beside one
lane of measurement and study, so five sessions can change the router side by side (decision 20). The lanes, the waves and the graph
are in section 4. Three things differ from the order of 2026-11-19 (decisions 16, 21 and 22), and
no item is renumbered.

### 2026-11-19: what the work since the first plan established

The project's goal is fast design iteration: routing a board must not be the slow step.

1. **The engine now re-routes a small change in seconds, and Lee cannot use that yet.** Item 6:
   coldfire with one part moved re-routes in 0.78 s where it took 380 s. It is reachable only from
   the command line. The plugin (item 7) is what puts it in front of Lee, so item 7 is the open item
   closest to the goal. It needs the PC for its last check, and the PC is now reachable from a
   session with the clone's folder connected (see section 6).
2. **Making an expansion cheaper is used up; the next speed must come from fewer expansions.**
   Item 8 gave 1.25x to 1.31x on one thread against a 1.8x target, and its own analysis says what is
   left needs fewer expansions (item 9). Where the phase C target stands, from record 0012 (2-core
   VM, two threads):

   | board | at the first plan | now (record 0012) | target |
   |---|---|---|---|
   | video | 913 s | 627 s | 300 s |
   | coldfire | 300 s | 221 s | 100 s |
   | interf_u | about 41 s (item 4's A/B) | 23.6 s | 15 s |
   | all 8 demos | 1267 s | 887 s | |

3. **Much of the work after negotiation is repeated or failing.** Item 3's profile: 71% of
   interf_u's expansions come after negotiation; of the 20 costliest searches on video and coldfire,
   18 are whole-board searches after negotiation and 12 fail, some identically twice. A search that
   failed and is asked again with nothing changed can be answered without searching. That is exact
   and small, so it goes ahead of the heuristic work (item 23).
4. **Parallel negotiation is the riskiest item in the plan.** Batches average 1.43 nets on video
   and 1.26 on coldfire, so today's grouping caps the gain at 1.3x. One published router reports
   that batches need not be disjoint (SPRoute 2.0, in LITERATURE.md); pcb-routing tried
   whole-round snapshots and batches of six and dropped both. Item 12 therefore starts with an
   experiment that has a stop rule, before any of it is built in.
5. **High clearance is where the router is worst, and it is what Lee's boards are.**
   StickHub-rules takes 250 s against 7 s for StickHub: about 15 µs per expansion against 1.3 µs,
   with repair 70% of its time. pcb-routing's source gives item 10 a concrete shape (one count
   array per size class) and names its limit (one clearance for all new nets). Item 10 moves ahead
   of items 11 to 13.
6. **A clean competitor now shows what is reachable.** pcb-routing routes interf_u 200/200 (we
   194) and, with its faster options, coldfire 527/534 with 146 vias (we 516 with 276), both with
   no new DRC violation, on one core and 2x to 60x slower. Before items 14 to 16 build anything,
   a study says what its routes do that ours cannot (item 24).
7. **The second corpus is still blocked on Lee, and two items leaned on it.** Items 10 and 17 need
   high-voltage, high-current boards. A synthetic stand-in, labelled synthetic everywhere, and the
   corpus tooling are split out as item 25 so neither waits.
8. **Evidence for the GPU item is weaker than before.** The one published GPU router read in full
   gains less the fewer layers a design has, and on its five-layer cases most of the saving is CPU
   scheduling (FastGR, in LITERATURE.md). Item 19 stays last, with its go/no-go unchanged.

### 2026-11-19: new findings

"Run" means executed in the planning session of 2026-11-19; "read" means read in the code, the
settings or GitHub's API and not executed.

| # | finding | how obtained | goes to |
|---|---|---|---|
| G1 | The libFuzzer harness (`fuzz/fuzz_dsn.cpp`, the `KR_FUZZ` option) is built and run by no workflow. Only the mutation tests in `tests/test_fuzz.cpp` run. The harness can stop compiling unnoticed. | read (search of `.github/workflows` and the CMake files) | item 21 |
| G2 | Neither weekly gate has run on its schedule yet (the first Monday is 2026-11-23), and neither has run on `main`. The planner gate last ran on 2026-11-18 on pull request #15, before items 6 and 8 changed the router; the incremental gate last ran on #17, before item 8. The five most recent runs of each are all pull-request runs; none was started by hand. So coldfire with `--escape-planner` is unchecked on today's `main`. | read (GitHub API, workflow runs) | items 21, 26 |
| G3 | `release.yml` has never run, and the repository has no tag, not even for v0.1. Item 20 would be the first time the release build, the zips and the tag check run for real. | read (GitHub API: no runs, no tags) | item 21 |
| G4 | Nothing gates default coldfire, video or multichannel. The gate covers five small demos and two rules boards; those three boards hold 2192 of the 2875 connections and 851 of the 887 s (record 0012). A regression there shows only when someone runs the full benchmark by hand. | read (`tools/ci_regression.py`, the workflows) | item 26 |
| G5 | [PERFORMANCE.md](PERFORMANCE.md) was measured at `8770370`, before item 8. Its expansion counts still hold (items 4, 6 and 8 left the 8 demos byte-identical); its seconds and its cost per expansion do not. Items 9, 11, 12 and 13 state targets relative to "now". | read | item 22 |
| G6 | `tests/test_router.cpp` line 589 sleeps 150 ms to outlast a 100 ms poll. It passed 30 runs in a row when added (#22) and was left as is. It is the suite's one test that depends on wall time. | read | item 21 |
| G7 | Item 8 left caching Prim's pad distances until #17 merged. #17 is merged. | read | item 23 |
| G8 | This plan said "items 1 and 2 can start at once" and listed checks as of `ad2ffbd`, 24 pull requests ago. | read | fixed in this revision |
| G9 | Six branches other than `main` are on the remote; four are named in the status notes as merged. Git cannot confirm that for three of them (table in section 6). | run (`git ls-remote`, diffs against the squash commits) | decision 8 |
| G10 | `AGENTS.md` said "continue from the first item that is not done", which was the numeric order. With numbers kept and the order changed, that sends the implementer to item 5, which is blocked. | read | fixed with this revision |

Checked and found sound: `main` at `3e7e529` builds and 161 of 161 `ctest` cases pass (run); branch
protection still requires the seven checks `AGENTS.md` names, with up-to-date branches, linear
history and resolved conversations (read, GitHub API); no pull request and no issue is open (read).

### 2026-11-19: what that does to the order

- **Item 7 no longer waits its turn.** It shares no file with the router work, so it runs beside
  everything else, and it is the item Lee will notice.
- **A second guard round comes first** (item 21, done 2026-11-19), for the same reason as item 2: G1 to G3 and G6
  are things the project relies on and no machine checks, and the speed items are about to change
  output on purpose.
- **The big boards get a gate before the items that move them** (item 26). Until it exists, the
  only check on coldfire and video is a 25-minute benchmark run by hand.
- **Measure again before setting out** (item 22): the relative targets of items 9 to 13 get
  absolute numbers from today's `main`.
- **Exact savings before changed output**: item 23, then item 9.
- **Item 10 before items 11 to 13** (point 5 above), once item 25 gives it boards.
- **Expensive steps, and how the order protects them:**
  - The full benchmark (about 25 minutes for HyperRoute on the VM) and the comparison with the
    other routers (three hours ten minutes on 2026-11-19) are the costly steps. An item whose
    output is identical proves that with the determinism tool and a session comparison and adds
    no comparison run. The comparison is re-run only when another router has a new version, or at
    item 20.
  - Once item 26 exists, nobody waits for the big boards: the weekly run checks them, a pull
    request that changes output updates their baselines from its own benchmark record, and only
    the release needs a green run at the commit being tagged.
  - Everything that needs Lee's PC is collected into one linked session with the clone's folder
    connected: the thread sweep and the many-core determinism check (item 22) and the GUI check
    (item 7). The 8-thread figures of items 12 and 13 and the GPU decision (item 19) come later
    and need it again.
  - The release (item 20) is last, after everything that can change output.

Combined speed target after phase C, default settings, 2-core VM, routed counts not below today's:
**video 300 s or less, coldfire 100 s or less, interf_u 15 s or less.** Unchanged.

### 2026-11-19, evening: the next ten, for speed and completion

Lee asked for the next ten items, chosen for performance and completeness and drawing on the day's
research ([LITERATURE.md](LITERATURE.md)). No item is added or renumbered: ten of the 19 open items
are picked and ordered, and seven of them gain steps from the research. Every such step is a
hypothesis from a source's own claim; none is measured on this router.

What decides the choice:

1. **The speed target is on the 2-core VM, so it is reached by fewer expansions, not by threads.**
   Items 23, 9 and 11 cut expansions and can be judged on the VM. Items 12 and 13 are judged at 8
   threads on Lee's PC, which no session can measure yet (section 6). Item 12 stays in the ten for
   its experiment, which is measured in expansions; item 13 is the eleventh (decision 16).
2. **Most of what is unrouted is on video, and nothing looks at it before item 15.** Record 0013:
   177 of 2875 are unrouted: video 111, multichannel 40 (parts outside the outline), coldfire 18,
   interf_u 6, StickHub 2. Item 24 studies interf_u and coldfire only, because pcb-routing does
   not finish video. Item 24 gains a video part.
3. **High clearance stays in**: it is the worst measured case and what Lee's boards are
   (items 25 and 10).
4. **Two things read in the code on 2026-11-19 that the research depends on:**
   - `astar_weight` is 1.0 by default (`include/kr/router.hpp`), so the default search runs with a
     heuristic that does not overestimate. A lower-bound heuristic (item 9) and the deterministic
     mode of parallel search inside one connection (item 13) both need that.
   - A connection that cannot be routed runs a corridor search, a window search and a
     fallback-window search before it gives up (`route_net_from` in `src/router_search.cpp`). The
     later ones repeat the earlier ones' work. Item 23 counts that and item 9 can cut it.

The ten, in order of work. "Adds" names what the research gives the item; the steps are in each
item's **Do**.

| order | item | for | adds |
|---|---|---|---|
| 1 | 22 Re-baseline the profile | measure | nothing; the VM half is enough to start item 23 |
| 2 | 26 Weekly gate on all 8 demos | guard | nothing; it must exist before items 9 to 14 move the big boards |
| 3 | 24 Differential study | completion | video's misses grouped by cause; fastroute as a second reference |
| 4 | 25 Corpus tooling, synthetic stand-in | boards for item 10 | nothing |
| 5 | 23 Exact savings | speed, same output | the search chain counted; a failure that never met its window's edge |
| 6 | 9 Obstacle-aware heuristic | speed | the backward pass as an exact failure test; a landmark table as the comparison |
| 7 | 10 Constant-time clearance | speed on high-voltage boards | the cost of stamping measured; lazy shared pages; one paper to read first |
| 8 | 11 Congestion-aware global routing | speed, video's convergence | no field solve; coarse work counted in the gated total |
| 9 | 12 Snapshot batches | speed with cores | schedules from SPRoute 2.0; two convergence candidates |
| 10 | 14 Region rip-up and re-negotiation | completion | cheaper mechanisms tried first; no longer waits for item 13 |

Not in the ten: item 7 (the plugin; it shares no file with these and can run in a session of its
own, decision 17), then 13, 16, 15, 17, 5, 18, 19, 20 in that order.

### 2026-11-18: the first reassessment (kept: the items cite its findings)

Since pull request #3 the work had mostly bought completion and paid for it in time. (#3's video
run was cut at a 600 s limit, so its total flatters it; coldfire shows the direction.)

| measure (2-core VM, default settings) | #3 | at `ad2ffbd` |
|---|---|---|
| all 8 demos, router time | 779 s | 1267 s |
| coldfire | 139 s | 300 s |
| video | 605 s (hit the limit) | 913 s |
| routed, KiCad's count | 2658/2875 | 2691/2875 |

1. **Speed had gone backwards while completion gained 1.2 points.** CPU speed moved ahead of the
   remaining completion work.
2. **Completion by tuning is exhausted.** The sweep (seven settings, three finer grids) ruled out
   every single knob. The six connections left on interf_u need several nets moved at once, which
   is new algorithm work (item 14).
3. **Incremental routing was the shortest way to re-routes in seconds.** Done as item 6.
4. **The benchmark set does not look like Lee's boards.** The demos are logic boards. Lee's are
   high-voltage and high-current: wide classes, clearances in millimetres, pours.
5. **The plugin and the harness use an interface KiCad is removing.** Four files import the SWIG
   `pcbnew` module: `kicad_plugin/hyperroute/action.py`, `tools/kicad_roundtrip.py`,
   `tools/rule_corpus.py` and `tests/python/test_plugin.py`. (Since item 6,
   `tools/incremental_check.py` does too.)

Its findings. "Run" means executed in the planning session of 2026-11-18; "read" means read in the
code or settings and not executed.

| # | finding | how obtained | goes to |
|---|---|---|---|
| F1 | KiCad's IPC API in versions 9 and 10 cannot export files; export and headless use arrive in KiCad 11 (KiCad developer documentation, "For Add-on Developers"). An IPC plugin on KiCad 10 therefore cannot ask KiCad for the DSN. | read, on the web | items 7, 18 |
| F2 | SWIG support was removed from KiCad's nightlies; the documentation now says only "a future version" for the release. | read, on the web | items 7, 18 |
| F3 | Withdrawn in review. A stale history page already fails `ctest`: `test_committed_page_is_up_to_date` in `tests/python/test_tools.py` compares the page with a fresh render. The first pass searched for the command-line `check` and missed the test. | read, after a reviewer pointed to it | nothing to do |
| F4 | The plugin's two live-flow tests skip wherever `pcbnew` is missing, and the only CI job with KiCad builds without tests. They run nowhere. | run (2 of 7 skipped); CI read | item 2 |
| F5 | Python coverage is not gated. Measured: 80% overall, `tools/kicad_roundtrip.py` 65%, `kicad_plugin/hyperroute/action.py` 48%. The gap is the code that needs KiCad. | run | item 2 |
| F6 | The escape planner has no gate board. coldfire and video, the boards it changes, are outside the gate. Item 15 wants it on by default. | read | item 2 |
| F7 | "The same output on every platform" is checked on Linux only. No test compares a session across Linux, Windows and macOS. Lee's PC is Windows. | read | item 2 |
| F8 | The version is written three times (`CMakeLists.txt`, twice in `src/cli.cpp`), and the release workflow does not compare the tag with it. | read | item 2 |
| F9 | Every command-line option is in `README.md` today, but nothing checks it. The open branch adds three flags and no README rows. | run (script over `src/cli.cpp` and the README); branch diff read | items 1, 2 |
| F10 | The open branch adds a full-grid `forbid` array to the search context. `allocate()`'s per-context byte count, which sizes the thread pool against `max_scratch_mb`, is unchanged. It is allocated on first use, so only contexts that run penalised passes pay. | read | item 1 |
| F11 | `README.md` ships in the command-line zip with links into `docs/`, which is not in the zip. | read (`release.yml`) | item 20 |
| F12 | `main` is protected: seven required checks, the branch must be up to date, linear history, conversations resolved, administrators included. A documentation-only pull request still runs all seven. | read (GitHub API) | `AGENTS.md` |
| F13 | MSVC warnings are advisory in CI (`KR_WERROR=OFF` on Windows only). | read | item 2 |

Checked and found sound: the branch's `bar_reverse_conflicts` builds its `hits` and `reach` lists
in step (`conflicts()` appends), and `main` and the branch both build and pass their tests here.

## 2. Rules for the implementer

The standing rules are in [AGENTS.md](../AGENTS.md) at the root of the repository, and only there.

## 3. Decisions for Lee

None of these blocks the implementer: each has a working assumption. Rows marked **settled** are
kept for the record.

| # | decision | working assumption | why | what reverses it |
|---|---|---|---|---|
| 1 | Which of Lee's boards form the second corpus, and may they be committed? | Yes to committing, since the repository is private. Item 5 waits for the boards themselves. | The repository is private. | Lee says no: the corpus lives outside the repository and only result tables are committed. |
| 2 | Where thread scaling is measured. | On Lee's PC, in a session linked to it. **Since 2026-11-20 a session can run commands on Windows itself there** (the desktop app's command tool; the device shell is still a 2-core Linux machine). Read that day: AMD Ryzen 9 9950X3D (the machine reports itself as 9950X3D2: read again 2026-11-21), 16 cores and 32 threads, 126 GB, Windows 11 Pro; KiCad 10.0.8 with its demos; Visual Studio 18 2026; the clone at `D:\github\hyperroute`. The first sweep was run there the same evening (item 22; finding H8). Later sweeps are item 27's third step. | CI and the VM have too few cores. | Lee names another machine, or the tool is not there in the implementing session: then the commands in [PERFORMANCE.md](PERFORMANCE.md), "On Lee's PC", are for Lee. |
| 3 | Are video 300 s and coldfire 100 s on the 2-core VM the right bar? | Yes. Today: 627 s and 221 s (record 0012); item 22 measured the same routing again at 665 s and 251 s, so read either figure as within about 10%. **Proposal for the PC, not in force until Lee sets it (item 35, 2026-11-21).** Measured, one run, record `pc/0001` (`0acc613`, Clang 23.1.6, the PC in use): video 196.7 s, coldfire 58.3 s, interf_u 8.3 s. Proposed: video 60 s or less, coldfire 18 s or less, interf_u 4 s or less. The proposed figures are the implementing agent's (about 3.3x on video and coldfire and 2x on interf_u, hoped for from items 9, 27, 12 and 13); no measurement shows they can be reached. Until Lee sets figures for the PC, the bars above stand as written, for the machine they name. | They are the only machine every record so far shares. | Lee sets the bar on the PC after item 22 measures it there. |
| 4 | How many more vias are acceptable for the escape planner to be on by default (item 15)? | **Settled by Lee, 2026-12-15 (Step C9 approved).** At most 15% more than with it off, on the 8 demos in total. **Step C8 (#192) + Step C9 M2 A/B (#196, 2026-12-15):** selective 4-sided hollow QFP planning and dead-end 1-layer via omission brought 8-demo vias to **1,452 vs 1,309 (`+10.92% <= +15%`, PASS)**, `coldfire 534/534` (**PASS**), and `0` new DRC / no timeout across 8 demos + 5 key KRT (**PASS**), while `video` time is **`1.189×`** (`+18.88%`) for `+6` routed connections (`1,435/1,458`, `+9` demos overall). On 2026-12-15 Lee approved promoting `--escape-planner` to default (Step `C9` moves to `open` implementation, landing one output-changing PR at a time after `S8`/`S12`). | Vias are what a designer sees first; the item must cut them, not accept them. | Lee reverts to opt-in if full 29-board promotion surfaces an unexpected regression. |
| 5 | **Settled.** Incremental routing before raw speed. | Done as item 6. | | |
| 6 | The implementing model. | Opus 5.5, named by Lee on 2026-11-20, in several sessions at once (decision 20). | Nothing in the plan depends on the model; the waves of section 4 depend on there being more than one session. | Lee names another. |
| 7 | **Settled.** coldfire with `--escape-planner` is gated weekly, not on every pull request (item 2). | | | |
| 8 | **Settled by Lee, 2026-12-15 (Step H3 closed).** Delete the stray remote branches? | Done. `#145` archived the 54 unmerged branches' unique files and deleted the 51 shared-history remote branches; on 2026-12-15 the remaining three separate-root branches were preserved as tags `archive/feature-split-router` (`52ae434e`), `archive/feature-track-pcb-routing` (`6ee752ed`), and `archive/wip-items-1-2` (`e10c8842`) and deleted from `origin`. | Preserves separate histories as tags while keeping `origin` clean. | None (tags preserve full history). |
| 9 | **Settled.** Python coverage floor in CI: 80% over `tools` and `kicad_plugin`; 89% measured. Lee's preferred 90% waits for item 7, which replaces the plugin's dialog. Since item 7 (2026-11-19) 96% is measured; the floor is still 80% and can go to 90% when Lee says. | | | |
| 10 | Is item 8 closed at 1.25x to 1.31x, short of its 1.8x target? | Yes. What is left needs fewer expansions, and that is items 23 and 9. | Item 8's own analysis; four further candidates were measured and not kept. | Lee wants the 1.8x: a new item for the two changes item 8 judged unsafe for identical output. |
| 11 | Item 10 (high clearance) before items 11 to 13? | Yes. | High clearance is the worst measured case (about 35x slower) and is what Lee's boards are. | Lee's boards turn out not to be limited by clearance (item 5 or 25 shows it): item 10 goes back behind item 13. |
| 12 | Keep item numbers and add 21 to 26, or renumber in order of work? | Keep. | Other documents and the benchmark records' labels cite items by number. | Lee prefers one numbered order: renumber, and fix every citation in the same pull request. |
| 13 | A weekly run of all 8 demos in CI (item 26)? | Yes, weekly and by hand, not required on pull requests. Measured in item 26: 13 to 17 runner minutes a run (two runs; the guess was 30 to 60), plus one run for each pull request that edits the baselines. | G4. | Lee prefers the minutes: the run is by hand only, before a release. |
| 14 | Should the planner and incremental gates also run on pull requests that touch their source files (item 21)? | Yes, by path filter, not as required checks. | G2: "run it by hand before merging" was not done for #17 or #18. | Lee prefers the minutes: the rule stays a rule. |
| 15 | The synthetic high-voltage stand-in (item 25): what widths and clearances? | Proposals in the item, taken from the rules corpus already here (a 1.5 mm clearance rule and a wide POWER class), plus one wider and one higher step. As built by item 25: POWER at 0.8 and 1.6 mm, HV clearance at 1.5 and 3.0 mm. Still Lee's to decide; since 2026-11-20 the figures are options (`--stand-in --power-widths MM,MM --hv-clearances MM,MM`), so real classes need no code change. | Lee's real figures are not in the repository. | Lee gives the classes of a real board: the stand-in uses those. |
| 16 | **Reversed by Lee, 2026-11-20** ("we should be taking advantage of parallelisation"): the cores come first. Items 27, 12 and 13 are taken before items 9, 14 and 10 when sessions are short (section 4). The row as it stood: Speed that the VM can measure (items 9 and 11) before thread scaling (item 13)? | Yes: item 13 is the eleventh, after the ten. | The target is set on the 2-core VM, and the 8-thread figures of items 12 and 13 cannot be measured until a session can run the Windows build on the PC. | Lee gives the PC's core count and a way to run the build there: item 13 moves ahead of item 14, and item 12's build-out is judged on the PC. |
| 17 | Is the plugin (item 7) outside the next ten? | Yes. It is not counted in the ten and can run beside them in a session of its own. | Lee asked for performance and completeness; the plugin is neither, though it is how the re-route in seconds reaches him. | Lee wants it first: it goes to the head of the order. |
| 18 | What "match and exceed the other routers" means. | On every demo: no new DRC violation; at least as many routed as any other router routes there cleanly; and no slower than the fastest router that routes at least as many cleanly. Times of routers that leave violations are shown beside and are to be passed where the cores allow, without a promise. In total at least 2835/2875 (fastroute: 2818, with violations) and all 8 demos in under 622 s on the 2-core VM (AutoRoute's total; the phase C targets come to about 430 s). The bar per board is in section 1, "2026-11-20". **Proposal for the PC, not in force until Lee sets it (item 35, 2026-11-21).** Measured, one run, record `pc/0001`: all 8 demos in 268.0 s. Proposed: all 8 demos in under 90 s on the PC, with the 2835/2875 bar kept. The 90 s is the implementing agent's figure (about 3x), with no measurement behind it. Until Lee sets a total for the PC, the bar above stands as written. | It is the comparison Lee asked for, held to this project's own rule that a new violation is a regression. | Lee sets another bar, or another router's new version moves it: the comparison is re-run and the table follows. |
| 19 | How well must it use the cores? | On Lee's PC, at 8 threads, with the same output: **video in 120 s or less and coldfire in 39 s or less.** That is 3.5x of what one thread was measured at on 2026-11-20 (420.2 s and 136.9 s). Where it stands, measured the same day: video 338.1 s at 8 threads (1.24x), coldfire between 126.7 s and 156.1 s at any count (nothing). The 3.5x itself is still a target and not a measurement: it is what items 12 and 13 come to if both meet their own bars (about 3.7x, arithmetic). At 16 and 32 threads the first sweep is slower than at 8 on video (356.4 s and 361.2 s); the bar there is only "not slower than at 8" until a change gives those cores work. Each figure is the median of three interleaved runs with its range (H9). **Measured again on the PC at `0acc613` (item 35, 2026-11-21, Clang 23.1.6, three interleaved runs, the PC in use; `bench/sweeps/2026-11-21_pc-spread-1t-vs-32t/`):** at 1 thread video 202.7 s `[201.6..204.3]` and coldfire 57.9 s `[57.6..58.7]`; at 32 threads video 196.7 s `[193.7..205.4]` (1.03x, not resolved) and coldfire 58.1 s `[57.8..59.0]` (1.00x, not resolved), with the same sessions on all 8 demos. 8 threads were not measured in that spread. **Lee's bar of 120 s and 39 s at 8 threads stands.** The 1-thread times have roughly halved since (pull requests #56 and #58, and Clang in place of MSVC), so against the new starting points that bar is 1.7x and 1.5x, no longer 3.5x. **Proposal, not in force until Lee sets it:** keep 3.5x of the new 1-thread figures, which is video in 58 s or less and coldfire in 17 s or less at 8 threads (arithmetic, not a measurement). | Lee, 2026-11-20. Measured: more threads give at most 1.24x today (H8). | Item 27's measurement of the ready set, or item 12's experiment, shows 3.5x cannot be reached by scheduling: the bar is restated from what they measure, and parallel search inside one connection (item 13) carries the rest. |
| 20 | How many implementing sessions run at once? | As many as the current wave has items that share no file: up to five that change the router, and the measurement lane beside them. No fixed number. (Lee, 2026-11-20, asked for the cap of three first written here to be taken out.) | What stopped several sessions at once on 2026-11-19 was the shared usage limit with work unpushed (item 24). The rules in `AGENTS.md`, "Working side by side", answer that directly: claim the item with a draft pull request, push early, keep data in the branch. A cap only slowed the work. | Sessions stop at the usage limit again with a wave half done: Lee names a number, and the wave's order of priority (the cores first) says which items run. |
| 21 | Small boards' convergence (item 28) before or after the cores (items 27 and 12)? | After. All three change the negotiation loop, so they cannot run side by side. | Decision 16 as reversed. The cost: pic_programmer stays 8x behind fastroute until item 28. | Lee wants the small boards first: item 28 moves ahead of item 12 and item 12 re-measures against its result. |
| 22 | May item 13 start before item 12 has landed? | Yes: it now depends on the pool (item 27) and on item 23, not on item 12. | Item 13's batching uses disjoint boxes, not item 12's snapshots; waiting would leave half of each big board's time on one thread for longer. | Item 12's experiment shows a batching that item 13 should reuse: item 13 waits for it. |
| 23 | A memo of failed searches keyed by content (item 23)? | No: not built. The content key sees a net ripped up and put back as no change, so it finds repeats the exact key cannot (interf_u 12.3% of its expansions, StickHub 3.0%, video 4.88%, coldfire 0.01%); but its "same" is a 128-bit hash of the board's values, not a comparison, so a collision would change a route silently, and the plan asks for an exact memo. | The plan's rule for item 23: compare the whole identity on a hit, or prove a collision cannot answer. Neither can be done for the board's state. | Lee accepts a hash for a hit (a 2^-128 chance per pair of searches), or a later item finds a cheap exact comparison of the cells in reach: then a content memo would save about 12% on interf_u. |
| 24 | **Settled by Lee, 2026-11-21.** Where speed is measured, and where benchmark records are made. | On Lee's PC (decision 2 has the machine), not on the 2-core cloud machine: every timing, every comparison of speed and every benchmark record. Cloud machines and CI keep what does not depend on the machine: identical output, expansion counts, determinism, tests, and the gates' expansion and determinism checks. The gates' wall-time guard (`tools/ci_regression.py`, against baselines in seconds from a cloud machine) stays as CI's loose guard against a gross slowdown; it is not a measurement of speed. A possible speed improvement is tested on all 8 demos: a subset is a screen and rules nothing out. Sessions may measure while he is using the PC, and may install, upgrade and delete there what the work needs. A session that needs the PC and cannot reach it tells him at once. The rules are in `AGENTS.md`, "Speed is measured on Lee's PC". **Not restated by this:** the bars this plan sets on the 2-core VM (decisions 3 and 18, the phase C targets of section 1, the targets inside items). They need a baseline on the PC first, which is the first PC benchmark record; until Lee restates them they are read in expansions where an item gives one, and are otherwise open. | A 2-core machine can miss improvements that are real on the machine the router is used on. | Lee names another machine. |
| 25 | Integer costs (item 30): what makes them worth moving every baseline once? | Keep them only if, with no demo routing fewer and no new DRC violation, the time per expansion falls by at least 15% on interf_u and on coldfire, measured on Lee's PC with all 8 demos run and each board's figure given (decision 24). | Our guess is about 1.3x per expansion, worked from item 8's shares and not from a run; item 9 lowers the number of expansions and is worth more. | A measured gain under the bar that Lee still wants for its side effects (ties and results that do not rest on any platform's floating point); or the first step showing the ceiling is too low, which ends the item. |
| 26 | **Settled (2026-12-15, PR #205).** Multilevel routing (item 31): when is it tried? | **Closed NO-GO on a third coarse level; `N` stays unset.** Step S14 measured `1×–16×` synthetic tiled `video` (`1,458–23,328` connections, `0` new KiCad 10.0.8 DRC across `17/17` boards): two levels scale cleanly through `16×` (`<= 1.371%` coarse wall share, `9.40 s / 685.48 s`, `99.64%` hit rate, `<= 11.21 GiB` peak RAM), while `max_cells = 60M` coarsens the fine grid at `4×–16×` (a fine-grid representation limit, not a coarse-graph limit). | Measuring `1×–16×` proved two levels are sufficient at all sizes tried. | A future board whose coarse stage exceeds 20% of route time re-opens a third coarse level. |
| 27 | **Lee, 2026-11-21, evening; updated 2026-12-15.** What is prioritised. | **"Speed on the PC"** plus (2026-12-15) **Automatic Power Planes (`items 17, 65 [zone slice], 68`) prioritized into Wave 1** alongside Lee-approved `--wide-batch` default (`64`) and Phase P CPU compute (`79`, `80`), followed by `--escape-planner` default (`15`), regional repair (`14`), soft via renegotiation (`87`), and `MC9` (`81`). The bar of decision 18 is unchanged. | His answers. | Lee names another priority: the order of work is re-derived, and no item is dropped or renumbered for it. |
| 28 | How are the other routers run on the PC? | **Settled by Lee, 2026-11-22, 22:30 to 22:31 UTC.** In his words: "You have my approval to run pcb-routing on my PC"; "You may install the other routers (Freerouting, fastroute, AutoRoute, KRT, tscircuit) on my PC as well"; "If a router needs a toolchain I don't have please install it without asking my permission"; and, for HyperRoute's own tests, "You have my permission to run any tests on my PC if you want to test on a machine with more cores and memory than the runner / VM has". How the session will do it (its own choice, told to Lee, not his instruction): one folder for all of them, each fetched at a recorded commit or release, existing toolchains first, a manifest of everything installed, no run of another router during a HyperRoute timing run, and a stop for anything that needs a paid licence or an account. Nothing is installed yet. **Before this:** they were not run there until Lee said how: as they are (unpinned, upstream build scripts run as his user), as reviewed and pinned commits for PC runs only, or in a sandbox. Item 35's first record therefore holds HyperRoute's rows only and says so; the comparison of decision 18 stays record 0013's, made on a cloud machine, until then. | `AGENTS.md`, "Speed is measured on Lee's PC": ask him before the first build or run of one there. "Other routers are never pinned" is a settled rule for the comparison; pinning for PC runs would be an exception he must make. | Lee answers: the next PC record carries their rows, made the way he chose. |
| 29 | How is a PC benchmark record filed? | **Implemented in item 35 (2026-11-21) as series `pc` under `bench/history/pc/`**, beside the cloud records in `bench/history/` (which stop at 0015 and stay as they are). `tools/bench_history.py record --series pc --compiler ...` writes there, `report` renders a dedicated `(pc)` summary section without comparing cloud and PC seconds, and `tools/ci_regression.py`'s `baseline_record()` tracks the newest default-settings 8-demo record in `bench/history/pc/` once one exists. `pc/0001` reproduces record 0015's routed counts, vias, track lengths, expansions and 0 new DRC on all 8 demos. | `AGENTS.md` left the filing to item 35; this keeps cloud and PC seconds strictly separated while letting `FULL_BASELINES` track the live PC series. | Lee prefers one sequence with the machine in each record, or another series name: confirm or adjust before merging item 35. |
| 30 | **Settled by Lee, 2026-11-22.** What counts as complete when parts are placed off the board. | **Connections to pads off the board are not attempted and not counted.** His words, 18:28 UTC: "If parts are off the board then don't attempt to route them, and if all parts on the board have been routed then record that as 100% routed." 18:30 UTC: "'off the board' means anything not contained within the bounds of the board outline". 18:35 UTC: "A straddling pad should be counted as off board since it wouldn't be manufacturable". So a pad that is not wholly inside the outline is off the board, and a connection with such a pad is left out of the router's count and the benchmark's, for every router, with the number left out always shown beside the count. Item 36 builds it. On the demos it touches multichannel_mixer only (44 pads wholly outside, none straddling, 40 connections; 160/160), so the total of decision 18 reads 2835/2835 where it said 2835/2875. Records already filed keep 160/200. | His decision. A straddling pad cannot be manufactured. | Lee says otherwise. |
| 31 | What "100% routed" is measured on for coldfire and video: the benchmark's boards with the pours stripped, as today, or with the designers' planes kept? | As today: pours stripped, every net routed as tracks, all four layers open. | Every record is made that way. The designers made 112 (coldfire) and 218 (video) of their connections with planes, but keeping the pours is not easier for us today (`--keep-pours`: coldfire 444/478, StickHub 97/128, interf_u 141/164 with 4 new violations, 2026-11-22), and pours are item 17. | Lee wants the boards measured as their designers laid them out: item 17 moves ahead of item 15, and the bars of items 15 and 41 are restated on the kept-pour counts. |
| 32 | What may completion cost in work? | **Step S12 settled by Lee, 2026-12-15:** apply the **`M = 40M` sequential negotiation stop rule** from Step S11 (#171) / Step M5 (#175) (`0` lost connections on `video`, cutting sequential negotiation tail work). Earlier working bound: each item of phase K names its own bound in expansions (2% to 10%), and the 8 demos stayed within 25% of `pc/0003` (982.7M) before `#112`. The escape planner's cost is judged apart under decision 4. | Lee's priority is speed on the PC (decision 27), and `M = 40M` removes unproductive negotiation tail at zero completion loss. | Lee chooses a tighter or looser stop rule after Step `S12` records on all 29 boards. |
| 33 | The bar for a board that cannot be shown to be completable. | 100% stays the target on all five. Item 41 ends either there or with each open connection's cause and how it was shown, and Lee then says whether that board's bar is restated. Nothing is called unroutable because no other router routes it. | No router routes video completely with no violation, and none reaches 226 on StickHub; neither fact shows that it cannot be done. | Lee sets a bar per board now (for example video at the best clean count any router reaches). |
| 34 | **Settled by Lee, 2026-11-23; updated 2026-12-15.** "Hyper Route should support all of the features that KiCadRoutingTools does." What that takes, in what order, and how the router is given what a DSN cannot carry. | [KRT_PARITY.md](KRT_PARITY.md) is the list, feature by feature, with every row mapped to a plan item. Items 55–60 schedule the escape and differential-pair subset, and Step K3 (2026-12-13) turned the remaining parity features into costed plan items **65 to 72** (Phase N), grounded in Step K1's 1,045-open cause ledger (PR #154 against `krt-boards/0008`); what a DSN cannot carry comes through **a `.kicad_pcb` reader and writer** beside the DSN path ("sounds more flexible" than the IPC plugin: item 56 for pairs/stackup, extended to full board I/O in item 65). On **2026-12-15**, Lee pulled **items 65 (zone I/O slice) and 68 (Automatic Power Planes)** forward into Wave 1 alongside item 17 (`W1` settled); the rest of Phase N (**66, 67, 69–72**) stays after speed, completeness, v0.2 and items 55–60, and before placement (decision 40). Placement (items 42–49, 61), agent skills and renders remain for a future phase. | The gap is most of a toolchain (differential pairs, length matching, pours, package fanout, fab floors, placement), and about half of it needs facts the DSN does not hold. | Lee asks to pull any further item of Phase N forward. |
| 35 | **Settled by Lee, 2026-11-23.** Which parts does placement move? | His words, 08:41 UTC: "If components are off board (outside the board outline), then they should be placed from scratch. Any components that are already within the board outline should be considered as already placed and shouldn't be moved by default, although there should be a program option or argument to override this and allow a full placement from scratch." Three readings he agreed to at 08:59 UTC ("yes I agree with this"): **the test is on pads**, by item 36's one definition, so a part is on the board when every pad is, and a connector whose body overhangs the edge with its pads inside counts as placed; **a footprint locked in KiCad stays where it is even under the override**; **a board with no outline is refused by placement**, since it has no inside. Placement is "an option" (his word, 08:36 UTC); that it is off by default, so that with it off nothing changes, is our reading. The option's names are not chosen (item 42 proposes them). | His decision. It matches the completion rule (decision 30). | Lee says otherwise. |
| 36 | **Settled by Lee, 2026-11-23.** Power stage or dense digital? | Both: "I want to design a general solution, so they can be both. The program will need to infer which one a board is at run-time and choose an appropriate path" (08:42 UTC). Asked whether that is one label per board or per region and per net: "inference per region and per net as above" (08:45 UTC). So a region is a cluster of connected parts, each region and net is given its character from the evidence the board carries, and the two paths are two sets of weights and constraints inside one placer. A board of one kind is the case with one region. How regions are found is not decided (item 47). | Many boards are both: a converter has a power stage, a gate drive and a controller. | Lee wants one label per board after all, or names a third kind (analogue, radio) with rules of its own. |
| 37 | **Settled by Lee, 2026-11-23.** What does placement minimise? | "yes I accept weighted wirelength with hard constraints" (08:56 UTC), in place of "absolute minimum trace length by maximum packing" as first worded. Wirelength weighted per net is one term among several (density, the thermal term, routability). A placement that breaks a hard constraint is rejected however short its traces, and each hard constraint has a check of its own, reported apart from the score. **Not settled:** the weights; which rules are hard and which are penalties; where a rule comes from when the board's design rules do not hold it (access for assembly and rework is one). Item 46 names a first list of hard constraints as a proposal. | Close packing costs room to route, works against the thermal aim, and is bounded by rules that are not preferences (creepage, courtyards). In a power stage the thing to make small is the area of the switching loop, not total length. | Lee names the weights or the list. |
| 38 | Where do the current of a connection and the power of a part come from? | **Lee, 2026-11-23, 08:58 UTC:** "you would need to look up the datasheet attributes for the absolute values, and then infer the likely run-time current and power based on the arrangement of the parts." No field or hand-written file is required. Decision 43 adds an optional explicit dissipation field before inference. This also answers item 17's first "not decided". **Lee, 11:59 UTC, on how the lookup runs and from where:** "lookup inside every run, using https://pcbparts.dev/ and https://zenode.ai/. Once the values are known they should be cached, so subsequent runs use the cached values rather than incurring another API call." And at 12:00 UTC: "I have a subscription to zenode.ai". Asked how much of it one run may use, at 12:06 UTC: "as much as it needs". Told that whether a router anyone can run may call pcbparts.dev was not known until its terms were read, at 12:07 UTC: "they allow it" (his statement; the writing session has not read them). That replaces this row's first working assumption, which was a lookup step of its own. **Working assumptions that remain** (item 43): the cache is a file beside the board, each value with its source, its conditions and whether it is a typical or a maximum figure; a run that needs no part data makes no call; a part the cache holds is not asked for again unless a refresh is asked for; and when a service cannot be reached for a part the cache lacks, the run stops and names the parts, unless an option tells it to go on with labelled defaults. **Still open:** whether "you" is HyperRoute or a session at design time (assumed: HyperRoute, with no person typing figures in). | His decision. The cache is what keeps a second run of a board the same as the first and off the network. The first run of a board depends on what the two services answer that day, which the rule on output has to say in so many words (item 43). | Lee names another source, wants the cache somewhere else, or sets the rule for a service that cannot be reached. Zenode is metered by account (its own tool reports part records and AI spend for a billing period): the key comes from the environment and never goes in the repository, a log or a pull request. A run has no limit on what it spends there, by his word; it reports what it spent, and a limit is an option that is off unless he sets one. |
| 39 | **Stated by Lee, 2026-11-23, 08:43 UTC. Evidence updated 2026-12-17.** Is there a measured board to calibrate the thermal model against? | "no". Closed-form cases and refinement check the solver's equations. The independent comparison is outstanding (item 150). Hardware accuracy is **not validated**. Every temperature is reported as a simulation with its assumptions; a pessimistic surface loss is the default; no result is stated as a pass against a part's rated limit. What can be relied on is the ranking of placements of the same board under the same assumptions. **Lee, 2026-12-16:** a published measurement of somebody else's board counts as the measured board ("Item 155 - yes"), and item 155 is the validation step. Until its comparison is in item 45's report claims stay limited to the verification actually run; after it the report names the boards and the differences found. The rest of this row stands: the pessimistic default, and no result stated as a pass against a part's rated limit. | Without a measurement nothing else can be claimed. | A measured board appears (one Lee has already built would serve): item 45 gains a validation step and its report says which board. |
| 40 | **Settled by Lee, 2026-11-23.** When are the placement items (42 to 49) worked? | After everything else: the last step of the order of work, after the gap is closed and after the release. Asked whether sessions should start building placement now, alongside the current work, or leave it queued until everything else in the plan is finished: "leave it queued until everything else in the plan is finished" (12:06 UTC). So no session takes an item from 42 to 49 while an item of an earlier step is open. | His decision. It agrees with speed on the PC first (decision 27), then completeness (2026-11-22), and with his "for a future phase" of the same day in another session (pull request #83, open when this was written). | Lee says to start it. Nothing in the items themselves would stop that: item 42 needed only item 36, which is done since 2026-11-23, items 43, 45 and 46 can be worked side by side after it, and only item 49 waits for item 17. |
| 41 | Should any of TopoR's 15 numbered gaps ([TOPOR_COMPARISON.md](TOPOR_COMPARISON.md)) become a plan item? | **None becomes a plan item until Lee names it; the order of work stays unchanged.** Step K3 (2026-12-13) cross-checked all 15 gaps against existing items and Phase N (65–72): **8 are covered** (gap 2 diff pairs: 56–60, 69; gap 3 octilinear delay/length matching: 58–60, 69; gap 4 blind/buried/in-pad vias: 66; gap 5 BGA escape: 15, 55, 70; gap 6 pours: 17, 68; gap 10 PCB pin swap + ECO: 70 via 65; gap 11 layers allowed per net: 67; gap 14 teardrops, channel neck-down, per-layer widths, region rules: 67, 71). **2 are partially covered** (gap 8: item 16 slides parallel segments apart — ask whether a full board-wide dual min/nominal clearance & width model is wanted; gap 15: placement is 42–49/61 and incremental re-route is 6–7 — ask whether elastic post-route part nudging is wanted). **5 remain genuinely distinct** from KRT parity and need Lee's yes/no: **(1)** any-angle and arc geometry (plus arbitrary-angle serpentines from gap 3), **(7)** Pareto / convex-hull choice of multiple routing variants by via price, **(9)** flexible fixing (keep topology while copper moves), **(12)** complete illegal draft with violations marked (conflicts with the standing zero-new-DRC gate), and **(13)** single-layer boards with automatic jumpers — plus gate swapping / automatic KiCad schematic back-annotation from **(10)**. | Most of TopoR's designer-visible gaps overlap KRT parity; the remaining five either require a different topological geometry engine (1, 9), contradict the zero-new-DRC gate (12), or target niches not yet seen in Lee's boards (7, 13). | Lee names any of gaps 1, 7, 8 (dual nominal), 9, 10 (schematic ECO / gate swap), 12, 13 or 15 (elastic nudging) to promote: each promoted gap gets a numbered plan item with its own cost estimate and **Done when**. |
| 42 | **Settled by Lee, 2026-12-17.** Which KiCad version applies to the remaining items? | Use **KiCad 10.0.9** for all remaining plan items. This includes the benchmarks, DRC and release gates. Keep the original version in past results. | Lee specified a version after the decision of 2026-12-16 to use the latest release. | Item 136 uses 10.0.9 as the reference for comparison with KiCad 11. Keep the version change in item 162 on hold while this instruction applies. |
| 43 | **Stated by Lee, 2026-12-17.** Which inputs should HyperRoute read? | Read part power from footprint fields (163) and add Altium, Allegro and Gerber readers (164–168). Keep DSN/SES and native KiCad support, including decision 42. The new readers must work without going through KiCad. | Lee wants the router to work across design tools. | Lee changes the requested formats. A file lacking design intent limits what may be done with that file. |

Assumptions that differ from the first plan, for Lee to confirm by merging: 11 changes the order
of phase C; 12 gives up "20 numbered items" as the plan's shape; item 5's tooling and item 10's
corpus fix move to the new item 25. None overturns a decision recorded as settled in `AGENTS.md`.
The evening revision of 2026-11-19 differs from #25 in three ways: item 7 is no longer in the
first line of the order (17), item 13 follows item 14 (16), and item 14 no longer depends on
item 13.
The revision of 2026-11-20 differs from #27 in five ways: decision 16 is reversed on Lee's word
(the cores first); item 13 depends on item 27 and no longer on item 12 (22); item 14 may run beside
items 9 and 10 instead of after items 11 and 12; the two convergence candidates leave item 12 for
the new item 28 (21); and item 15 also waits for item 29. None overturns a decision recorded as
settled in `AGENTS.md`.
The revision of 2026-11-21 adds items 30 and 31 on Lee's word, after the gap is closed, and one
bullet to item 11. It reorders nothing and overturns no decision.
The revision of 2026-11-21, evening, differs from #53 in five ways: item 35 is new and first;
items 9, 10, 14, 27, 29, 32, 33 and 34 depend on it; item 34 goes ahead of item 10 in the grid
lane (the dotted arrow is turned round); item 30 moves from "after the gap is closed" to the wave
after item 9; and items 24 and 29 are taken after the speed items. Item 10 now follows items 9
and 34, which goes further against decision 11's working assumption than the revision of
2026-11-20 did. It overturns no decision
recorded as settled; it leans the order towards speed where Lee had asked for speed and
completeness together (decision 27 says so).
The revision of 2026-11-22 differs from #70 in four ways: items 36 to 41 are new; item 14
depends on item 39 and no longer on item 24; item 15 depends on items 37 and 40 and no longer
on items 11 and 24; and decision 30, Lee's, changes what is counted (multichannel_mixer is
complete at 160/160). It reorders the speed items in no way and overturns no decision recorded
as settled.
The revision of 2026-11-23 adds items 42 to 49 and decisions 35 to 40 on Lee's word. It changes
no item already here: not its row, its section, its dependencies or its place in the order. One
word of the order changes: the step that was headed "Last" is headed "Then", because a step now
follows it. **Decision 34 is not in this file:** it is in pull request #83 (KiCad Routing
Tools' features), open when this was written, so the numbers here start at 35 and the two do
not collide. Item 44 answers one of item 17's "not decided" questions (decision 38); item 17's
own section is left as it is, for whoever takes item 17 or for Lee to say.
The revision of 2026-12-13 (Step K3 / decision K4) adds items 65 to 72 (Phase N, KRT feature
parity) and decision 41 (TopoR's 15 numbered gaps). It changes no existing item (1 to 64): not
its row, its section, its dependencies or its relative order. Step 9 holds items 65 to 72 after
speed, completeness, v0.2 and items 55–60, and placement with thermals stays last as step 10
(decision 40).

## 4. The items

Status is one of `open`, `in progress`, `blocked` or `done YYYY-MM-DD`.

"Runs" says where the work can be done: **CI** (build, tests and the gate are enough), **VM** (a
cloud machine with KiCad 10, for the full benchmark), **PC** (Lee's machine), **Lee** (needs an
answer or an action from him). **Since 2026-11-21 (decision 24) every timing and every benchmark
record is made on the PC, whatever this column says:** "VM" now means that the rest of the
item's work can be done on a cloud machine.

| # | item | runs | touches | depends on | status |
|---|---|---|---|---|---|
| 1 | Land the dense-negotiation branch | VM | router, CLI, gate baselines | | done 2026-11-18 |
| 2 | Checks that nothing performs today | CI | CI, tests, tools, version | | done 2026-11-18 |
| 3 | Per-phase profile, round-trip timing, thread sweep | VM, PC | router report, bench tools | 1 | done 2026-11-18 |
| 4 | Split `router.cpp` (pure move) | CI | router | 3 | done 2026-11-18 |
| 5 | Lee's boards as the second corpus | VM, Lee | corpus | 25, Lee | blocked |
| 6 | Incremental routing in the engine | VM | router, reader, writer, CLI | 4 | done 2026-11-19 |
| 7 | Plugin on the IPC API, with incremental modes | VM, PC | plugin, exporter | 6 | in progress |
| 8 | A* memory layout and heap, identical output | VM | router search | 3, 4 | done 2026-11-19 |
| 9 | Obstacle-aware heuristic | VM | router search | 22, 23, 35 | done 2026-11-22 |
| 10 | Constant-time clearance for wide and high-clearance classes | VM | router grid | 22, 25, 35 | done 2026-11-22 |
| 11 | Congestion-aware global routing | VM | router | 9 | done 2026-12-15 |
| 12 | Snapshot batches: negotiation that scales with cores | VM, PC | router negotiation | 22, 27 | done 2026-12-15 |
| 13 | Endgame, second chance, repair and clean-up in parallel | VM, PC | router endgame, repair, clean-up | 23, 27 | done 2026-12-15 |
| 14 | Region rip-up and re-negotiation | VM | router repair | 23, 35, 39 | done 2026-12-16 |
| 15 | Escape planner by default; video to full completion | VM | router escape | 14, 29, 37, 40 | done 2026-12-16 |
| 16 | Post-route optimisation | VM | router clean-up | 13, 24 | done 2026-12-14 |
| 17 | Pours and power nets | VM | router, harness | 25 | in progress |
| 18 | KiCad 11 readiness: the harness without SWIG | VM | tools, CI | 7 | done 2026-12-16 |
| 19 | GPU backend spike, with a go/no-go | PC | new backend | 13 | done 2026-11-28 |
| 20 | v0.2 release | CI, PC, Lee | release, docs | 7, 19, 21, 26, 88 | open |
| 21 | Checks that nothing performs, second round | CI | CI, tests, release workflow | | done 2026-11-19 |
| 22 | Re-baseline the profile; thread sweep on the PC | VM, PC | docs, bench records | | done 2026-11-20 |
| 23 | Exact savings: search memo by hash, Prim distance cache | VM | router search, grid, endgame, report | 22 | done 2026-11-20 |
| 24 | Differential study against pcb-routing | VM | tools, docs | | done 2026-11-23 |
| 25 | Corpus tooling and a synthetic high-voltage stand-in | VM | bench tools, corpus | | done 2026-11-19 |
| 26 | Weekly gate on all 8 demos | CI, Lee | CI, gate baselines | 21 | done 2026-11-19 |
| 27 | A worker pool with work stealing, and scheduling by dependence | VM, PC | new scheduler, router negotiation, report, bench tool | 22, 35 | done 2026-11-22 |
| 28 | Convergence of negotiation on the boards that route completely | VM | router negotiation, report | 12 | done 2026-11-23 |
| 29 | The escape planner measured again on today's `main` | VM, PC | bench records, docs | 35 | done 2026-11-23 |
| 30 | Integer (fixed-point) search costs, and the exact savings they allow | VM, PC | router search, heap, negotiation costs, gate baselines | 9 | done 2026-11-22 |
| 31 | Multilevel routing above a size threshold | VM, PC | router global stage, corpus tools, CLI | 11 | done 2026-12-15 |
| 32 | Two build experiments on the PC that change no route: allocator, profile-guided build | PC | build files, docs, bench sweeps | 35 | done 2026-12-15 |
| 33 | Three counts: legality tests a cost test would skip, failures from the target's end, pin order | VM, PC | router search (counters), report, docs | 35 | done 2026-11-22 |
| 34 | Large pages for the grid's arrays | PC, VM | router grid (allocation), CLI | 35 | done 2026-11-22 |
| 35 | The first benchmark record on the PC, and the tools to measure there | PC, VM | bench tools, bench records, gate baselines test, docs | | done 2026-11-21 |
| 36 | Pads off the board are not routed and not counted | CI, VM, PC | router count and report, bench tools, history page, plugin, docs | | done 2026-11-23 |
| 37 | The DSN reader loses a pin whose part reference is quoted | CI, VM, PC | reader, report, gate baselines | | done 2026-11-23 |
| 38 | The cause of every open connection, in the benchmark's own output | VM | bench tools, history page | 36, 37 | done 2026-11-23 |
| 39 | The last passes run out of budget: connections with a clear path left open | VM, PC | router endgame, repair, report, gate baselines | | done 2026-12-14 |
| 40 | Paths the search accepts and the conflict count refuses | VM, PC | router search, grid, diagnostics, gate baselines | | done 2026-12-13 |
| 41 | Every demo complete, or each open connection accounted for; then held by the gate | VM, PC | router, gate baselines, docs | 14, 15, 38 | in progress |
| 42 | Parts in and out: what placement reads from the board and writes back | CI, VM | new board reader and writer, CLI, docs | 36 | done 2026-12-16 |
| 43 | Part data: looked up in the run from pcbparts.dev and Zenode, and cached | VM, Lee | new lookup, part-data cache, CLI, docs | 42 | done 2026-12-16 |
| 44 | Design current per connection and power per part, inferred from the circuit | VM | new inference, report, docs | 43 | done 2026-12-16 |
| 45 | A thermal and DC solver on the board's copper, verified without hardware | VM, PC | new solver, report, CLI, docs | 42 | done 2026-12-16 |
| 46 | The placer: weighted wirelength, hard constraints, scored by routing | VM, PC | new placer, CLI, corpus tools, docs | 42 | done 2026-12-16 |
| 47 | Regions and nets: power or digital inferred, and the weights and constraints of each | VM, PC | placer, new inference, corpus labels, docs | 44, 46 | done 2026-12-16 |
| 48 | The thermal term in placement: each part's heat superposed, corrected by the solver | VM, PC | placer, solver, docs | 44, 45, 46 | done 2026-12-16 |
| 49 | Place, route, verify: the loop over real copper, and width from current and copper weight | VM, PC | placer, router, solver, CLI, docs | 17, 47, 48 | done 2026-12-16 |
| 50 | Score whole nets and independent pad connections | CI | KiCad scorer, regression tests |  | done 2026-12-13 |
| 51 | Resume interrupted paired benchmark runs | CI, PC | benchmark harness, artifact receipts |  | done 2026-12-13 |
| 52 | Explain changed connectivity at the affected pads | CI, VM | diagnostics, native comparison, visual reports | 50 | done 2026-12-13 |
| 53 | Repair an open connection inside a witnessed neighbourhood | VM, PC | repair, candidate generation, tests | 14, 52 | done 2026-12-16 |
| 54 | Test on a held-out native KiCad corpus | CI, VM, PC | corpus manifests, benchmark tools | 50 | done 2026-12-13 |
| 55 | Test directional escape lanes and ordered bus fan-outs | VM, PC | escape planner, stress fixtures | 15, 54 | done 2026-12-16 |
| 56 | Carry pair and stackup intent through native KiCad I/O | CI, VM | board model, native KiCad I/O, report |  | done 2026-12-13 |
| 57 | Route coupled differential pairs and paired vias | VM, PC | pair routing, native geometry, verifier | 56 | done 2026-12-13 |
| 58 | Report differential delay and signed skew | CI, VM | electrical-length model, pair report | 57 | done 2026-12-13 |
| 59 | Validate meander geometries with offline field solutions | VM | signal-integrity fixtures and reference data | 56 | done 2026-12-13 |
| 60 | Tune skew locally against impedance and area budgets | VM, PC | pair tuning, cleanup, verifier | 58, 59 | done 2026-12-13 |
| 61 | Score placement alternatives by actually routing them | VM, PC | placement evaluation, corpus tooling | 46, 50, 54 | done 2026-12-16 |
| 62 | Verify board explanations and schematic intent against native facts | CI, VM | importer, diagnostics, IPC plugin | 50, 52, 56, 63 | done 2026-12-14 |
| 63 | Preview a route in KiCad before applying it | CI, VM, PC | IPC plugin, native comparison | 52 | done 2026-12-13 |
| 64 | Wide-batch CPU routing and parallel rip-up repair | PC, VM | router negotiation, endgame, repair, cleanup, CLI | | done 2026-12-16 |
| 65 | Full native `.kicad_pcb`, `.kicad_pro` and `.kicad_dru` board I/O | CI, VM | native board I/O, board model, CLI, docs | 56 | done 2026-12-16 |
| 66 | Blind, buried and micro-via spans, via-in-pad and drill-pair rules | VM, PC | board model, router grid, router search, verifier, native I/O, CLI | 65 | done 2026-12-16 |
| 67 | Full KiCad `.kicad_dru` custom rules, rule areas, keepouts and recovery ladder | VM, PC | rules resolver, obstacles, router grid, router search, verifier, CLI | 65 | done 2026-12-16 |
| 68 | Native copper pours, plane connections, thermal reliefs and stitching vias | VM, PC | router, native I/O, verifier, CLI, docs | 17, 65 | done 2026-12-16 |
| 69 | Single-ended length matching and bus/group delay matching | VM, PC | electrical-length model, router cleanup, native I/O, verifier, CLI | 60, 65 | done 2026-12-16 |
| 70 | Dense BGA/QFN escape parity, bus corridors and guide polylines | VM, PC | router escape, global router, router negotiate, native I/O, CLI | 55, 57, 66 | done 2026-12-16 |
| 71 | Post-route electrical, manufacturing and hygiene audits, impedance solver and teardrops | CI, VM, PC | router cleanup, verifier, electrical-length model, report, CLI, docs | 16, 58, 67, 68 | done 2026-12-16 |
| 72 | Whole-board routing orchestrator, declarative routing plans and IPC plugin parity tabs | CI, VM, PC | CLI, tools, IPC plugin, docs | 7, 63, 67, 68, 69, 70, 71 | done 2026-12-16 |
| 73 | Unblock `--wide-batch` worker cap and thread/memory scaling | PC | bench sweeps, docs, router scratch report | 64 | done 2026-12-14 |
| 74 | Parallelize `layer-change reroute` via `RepairOverlay` and DROP-LNS / checkerboard | VM, PC | router cleanup, repair overlay, tests | 16, 64, 73 | done 2026-12-15 |
| 75 | Two-level `32×32` tile-paged per-worker A* scratch | VM, PC | router grid, router search, router internal, tests | 73 | done 2026-12-15 |
| 76 | Read-set Thread-Level Speculation (TLS) for default sequential routing | VM, PC | router negotiate, router search, repair overlay, replay tool, tests | 64, 75 | done 2026-12-14 |
| 77 | Single-CCD deterministic MultiQueue / epoch-KBFS inside one slow A* search | VM, PC | router search, scheduler, heap, tests | 75 | done 2026-12-15 |
| 78 | Zen 5 AVX-512 SoA exact-clearance and optional deterministic `--portfolio N` | VM, PC | obstacles, geometry, router search, router, CLI, tests | 74, 75 | done 2026-12-15 |
| 79 | Parallel, AVX-512, and cached backward-heuristic rekey | VM, PC | heuristic, router search, parallel A*, tests | 77 | done 2026-12-16 |
| 80 | Two-CCD spatial job ownership (ForkGraph pattern) and 8/10-lane AVX-512 neighbor generation | VM, PC | router negotiation, router cleanup, router search, tests | 75 | done 2026-12-16 |
| 81 | Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals | VM, PC | global router, router negotiation, router search, tests | 31 | in progress |
| 82 | uProf IBS miss profile, conditional manual AMAC state machine vs SMT, and bounded deterministic CP-SAT / UNSAT-core conflict repair | PC, VM | router search, router repair, bench sweeps, tests | 80 | in progress |
| 83 | CPU-authoritative bulk GPU conflict-graph corridor/track MIS assignment and candidate scoring (RX 9070 XT) | PC, VM | build files, router negotiation, bench sweeps, tests | 31 | in progress |
| 84 | Batched GPU dense BGA escape and multi-layer assignment macros (RX 9070 XT) | PC, VM | router escape, build files, bench sweeps, tests | 55 | in progress |
| 85 | Live browser routing viewer (`--live[=PORT]`) | CI, VM, PC | CLI, router, live viewer, tests | | done 2026-12-16 |
| 86 | Best-so-far checkpoints, signal-safe graceful stop (`Ctrl+C`/`SIGTERM`), long-pass watchdog, and `--initial-session` resume | CI, VM, PC | CLI, SES writer, router, tests | | done 2026-12-16 |
| 87 | Soft high-via-cost renegotiation (`2.5×`/`1.6×`), mid-negotiation unroutable pruning, and bad-pass rollback | VM, PC | router negotiation, router cleanup, tests | 64 | done 2026-12-16 |
| 88 | Release packaging, CI guardrails and deterministic fuzzing | CI, VM | release workflow, release check, fuzz harness, bench history, dashboard doc | | done 2026-12-17 |
| 89 | Harness and timing-protocol hardening | CI, VM, PC | ab_bench, compare_routes, connectivity_score, paired_bench, placement_eval, tests | 18, 61 | done 2026-12-17 |
| 90 | Native KiCad arc copper parsing and differential-pair geometry/EM fidelity | CI, VM | kicad_pcb, diff_pair_router, diff_pair_inspector, diff_pair_tuner, length_match, board_audit, tests | | done 2026-12-17 |
| 91 | Remaining CLI flags and cross-module option plumbing | CI, VM | CLI, router, existing, routing_plan, part_data, bus_router, README, tests | 43, 66, 70, 72 | done 2026-12-17 |
| 92 | KiCad IPC plugin live-editor orchestration, native zone commit and non-blocking export | CI, VM, PC | kicad_plugin, routing_plan, tests | 7, 72 | open |
| 93 | Power-plane and closed-loop copper escalation hardening | VM, PC | power_planes, place_route_loop, current_sizing, existing, tests | 17, 49, 68 | open |
| 94 | Post-smoothing clear-path recovery, regional GND co-negotiation, KiCad 10.0.9 escape parity and negotiable escape lanes | VM, PC | router_escape, router_cleanup, router_repair, tests | 14, 15, 53, 55 | in progress |
| 95 | Large-board compute and memory scaling follow-ups | VM, PC | heuristic, router_portfolio, router_endgame, router_repair, tests | 81 | open |
| 96 | Thermal/DC solver and analytical placer scaling for large and complex boards | CI, VM, PC | thermal_dc, placer, region_infer, thermal_placement, tests | 45, 46, 47, 48 | in progress |
| 97 | Geometry and core test-hygiene cleanups | CI, VM | geometry, router_grid, router_internal, test_router, test_geometry, test_tools | | done 2026-12-18 |
| 98 | Automatic track cost on poured inner layers | VM, PC | pour_cost, obstacles, dru_rules, CLI, README | 65, 67, 68 | in progress |
| 99 | Clearance-margin metrics and spacious-first routing stage | VM, PC | router report, routing_plan, bench | 72 | done 2026-12-17 |
| 100 | Net assertions from datasheet bounds | CI, VM | net_bounds, board_audit, audit_report, CLI, tests | 71 | done 2026-12-17 |
| 101 | Layout reuse from a reference board | VM, PC | placement_reuse, placement_io, CLI | 46 | done 2026-12-17 |
| 102 | Placement intent audit with measured values | CI, VM | region_infer, board_audit, audit_report, tests | 47, 71 | open |
| 103 | Connector edge and mating-face placement rules | VM | placer, placement_io, floorplan schema, tests | 46 | open |
| 104 | Input pre-flight check with stable refusal codes | CI | CLI, kicad_pcb, placement_io, dru_rules, tests | 65, 67 | done 2026-12-19 |
| 105 | Copperhead golden microboards as a third test corpus | CI | bench corpus, C++ and Python tests | | done 2026-12-19 |
| 106 | Metamorphic degradation tests for post-route audits | CI | test_board_audit, test_audit_report | 71 | open |
| 107 | IPC-D-356 pad oracle for native `.kicad_pcb` reader | VM | native_roundtrip_check, Python tests | 65 | done 2026-12-19 |
| 108 | Checker disagreement ledger between verifier and KiCad DRC | VM | kicad_roundtrip, bench_history, BENCHMARK_HISTORY | | open |
| 109 | Canonical board-facts text view for `git diff` | CI | kicad_pcb, CLI, README, tests | 65 | open |
| 110 | Environment diagnostic report with `--doctor` | CI, PC | CLI, page_alloc, kicad_plugin, tests | | open |
| 111 | Copperhead out-of-process engine adapter for HyperRoute | VM | tools, OTHER_ROUTERS | | open |
| 112 | Designer-parity route survey across all 29 boards | VM, PC | bench, compare_routes, bench_history | | open |
| 113 | Harness self-test with empty, designer and offline rescore modes | CI, VM | connectivity_score, paired_bench, Python tests | | open |
| 114 | Input-order DSN permutation variance test | VM, PC | determinism, bench sweeps | | done 2026-12-19 |
| 115 | Copperhead parity gaps on existing placement, plane, audit, plan and corpus modules | CI, VM, PC | part_data, placer, region_infer, placement_eval, dru_rules, power_planes, board_audit, audit_report, routing_plan, cli | 43, 46, 47, 61, 67, 68, 71, 72, 93 | open |
| 116 | Audit of foreign copper in power pours (`PourIntrusion`) | CI, VM | board_audit, audit_report, tests | 68, 71 | open |
| 117 | Named DC load cases (`--dc-cases`) and linear-density current map | VM, PC | thermal_dc, CLI, visual_report, tests | 45 | open |
| 118 | Checked width repair of kept copper without rerouting (`--widen-kept`) | VM, PC | router_cleanup, current_sizing, verify, tests | 17, 71 | open |
| 119 | Coordinate point query for blockers and legal via sites (`--query-point`, `--query-via-sites`) | CI | CLI, router_grid, obstacles, tests | | open |
| 120 | Detour outlier audit and optional re-route gate | VM, PC | router report, router_cleanup, compare_routes | | open |
| 121 | What-if route without optional parts (`--without-parts`, `--without-dnp`) | VM, PC | CLI, board, region_infer, tests | 47 | open |
| 122 | Checked manual pre-routes (`--preroute`) and box rip-up (`--reroute-box`) | CI, VM | existing, routing_plan, CLI, tests | 72 | open |
| 123 | Pre-run time and memory estimate (`--estimate`) | PC | CLI, bench fit tools, PERFORMANCE | | open |
| 124 | Assembly heat and screw-access placement audit | CI, VM | board_audit, placement_io, tests | 102 | open |
| 125 | Bus airline crossing count and allow-listed equal-part swap | VM, PC | placer, bus_guidance, placement report, tests | 46, 61, 70 | open |
| 126 | `kicad-pcb-workflow` parity gaps on existing thermal, plane, rule, audit, pre-flight and survey modules | CI, VM, PC | thermal_dc, dru_rules, power_planes, kicad_pcb, board_audit, audit_report, placer, placement_io, compare_routes, tests | 42, 45, 46, 47, 49, 65, 67, 68, 71, 92, 93, 98, 102, 104, 108, 112, 115 | open |
| 127 | Continuous-geometry pad-access audit of every open connection | VM, PC | gap_report, pad explain tools, bench sweeps, tests | | done 2026-12-19 |
| 128 | Off-grid legal pad stubs and compatible access patterns | VM, PC | router_escape, router_grid, escape_lanes, CLI, tests | 127 | open |
| 129 | Transactional bounded shove as a repair move | VM, PC | router_repair, router_cleanup, verify, CLI, tests | | open |
| 130 | Scoped unroutability explanations from bounded window models | CI, VM | conflict_sat, router_repair, router report, CLI, tests | 82 | open |
| 131 | Bus lane-order alternatives on the 2-layer `fb_t2q` boards | VM, PC | bus_guidance, escape_lanes, bus_router, bench sweeps, tests | 127 | open |
| 132 | Public large-board corpus from permissively licensed designs | VM, PC | bench corpus, corpus tools, bench_history, BENCHMARKS | | open |
| 133 | External benchmark adapters (Koppar `autorouter-bench`, `pcb-corpus`, PCBWorld-Bench) | VM | tools, bench sweeps, OTHER_ROUTERS | | open |
| 134 | Variant performance matrix, oracle and sealed hold-out protocol | VM, PC | tools, heldout corpus, bench sweeps, BENCHMARKS | | open |
| 135 | Verified incumbent-plus-variant portfolio and conservative selector | VM, PC | router_portfolio, CLI, tools, tests | 134 | open |
| 136 | KiCad 11.0.0 release-candidate readiness matrix | VM, PC | kicad_noswig, kicad_roundtrip, kicad_pcb, kicad_plugin, CI workflows | | open |
| 137 | Signed and attested distribution: KiCad PCM package, Windows signing, macOS notarisation, SBOM and provenance | CI, Lee | release workflow, kicad_plugin, release check, README | 7, 20 | open |
| 138 | Route-quality report beyond completion | CI, VM, PC | router report, compare_routes, bench_history, tests | | open |
| 139 | Transactional post-route tidy passes with a protected-intent guard | VM, PC | router_cleanup, smooth, verify, CLI, tests | 138 | open |
| 140 | Return-via audit at signal layer transitions | CI, VM | board_audit, audit_report, tests | | open |
| 141 | Pin-pair topology and delay constraints (fly-by, T and star) | VM, PC | routing_plan, length_match, board_audit, router, tests | | done 2026-12-20 |
| 142 | Coverage ledger for the round's signal-integrity, power and manufacturing checks | CI | docs, test_board_audit, test_audit_report | | open |
| 143 | Independent exact-boundary clearance oracle at ±1 nm | CI | tests, geometry, exact_copper_simd | | open |
| 144 | Cross-machine route-identity matrix with a first-differing-stage report | CI, PC | determinism, CI workflow, router report | | open |
| 145 | Structure-aware fuzzing of the native `.kicad_pcb` reader with semantic assertions | CI | fuzz harness, kicad_pcb, CI workflow | 88 | open |
| 146 | Static analysis, hardened standard library and targeted mutation testing in CI | CI | CI workflows, build files, tests | | open |
| 147 | Fabrication-output connectivity check: Gerber and drill against the IPC-D-356 netlist | VM | tools, Python tests, BENCHMARK_HISTORY | 107, 167 | open |
| 148 | Per-phase peak-memory and endgame retry telemetry in the report | CI, PC | page_alloc, router report, CLI, bench_history | | open |
| 149 | Versioned dirty queue with bounded attempts for endgame and repair | VM, PC | router_endgame, router_repair, tests | 148 | open |
| 150 | Thermal verification cases, independent trace comparison and routed-demo resources | CI, VM, PC | tests, thermal_dc, bench, docs | 45 | open |
| 151 | Sub-layers through thick dielectric in the thermal solver | CI, VM | thermal_dc, tests | 45, 150 | open |
| 152 | Junction and case nodes from θJC and θJB, with heat entering through the pads | CI, VM | thermal_dc, thermal_placement, place_route_loop, part_data, tests | 43, 45, 48 | open |
| 153 | Surface loss that depends on temperature: natural convection by orientation, and radiation | CI, VM | thermal_dc, place_route_loop, tests | 45 | open |
| 154 | Forced air: flow speed and direction, and air warmed by the parts upstream | CI, VM | thermal_dc, thermal_placement, placer, tests | 48, 153 | open |
| 155 | Thermal validation against published measured boards and JEDEC package boards | CI, VM | tests, new fixtures, thermal_dc report, docs | 45, 152, 153 | open |
| 156 | Where each part's heat goes, and thermal what-if edits | CI, VM | thermal_dc, place_route_loop, report, tests | 45, 49 | open |
| 157 | A local data-sheet folder as a part-data source | VM | part_data_fetch, part-data cache, docs, tests | 43 | open |
| 158 | Drill depth-to-diameter and outline inside-corner radius in the fabrication audit | CI | teardrops, board_audit, audit_report, CLI, tests | | open |
| 159 | Finding-code reference in the user guide, checked against the source | CI | docs, new check tool, CI workflow | | open |
| 160 | One-line errors with the nearest name for an unknown option or plan key | CI | CLI, routing_plan, placer, tests | | open |
| 161 | CI guard against user-home paths in tracked files | CI | new check tool, CI workflow, bench sweeps | | open |
| 162 | Move to KiCad 11.0.0 when it is released: pins, harness, baselines and records | CI, PC | CI workflows, ci_regression, kicad_roundtrip, bench history, docs | 136 | open |
| 163 | Read operating dissipation from footprint fields | CI, PC | placement_io, current_infer, place_route_loop, thermal_placement, CLI | 42, 43, 44, 45, 48, 49 | open |
| 164 | A common board input contract and routing eligibility checks | CI | board, input model, rules, verifier, CLI | 56, 65, 66, 67 | done 2026-12-20 |
| 165 | Read native Altium Designer boards and project variants | CI | Altium reader, import fixtures | 164 | done 2026-12-20 |
| 166 | Read native Cadence Allegro boards | CI | Allegro reader, import fixtures | 164 | done 2026-12-20 |
| 167 | Read Gerber artwork, job files and drill data | CI | Gerber and drill readers, import fixtures | 164 | done 2026-12-20 |
| 168 | Cross-format routing and verification without an installed editor | CI, PC | CLI, verifier, cross-format fixtures, CI | 163, 165, 166, 167 | open |
| 169 | Rated heatsinks and explicit chassis contacts | CI, PC | thermal_dc, thermal_placement, tests | 152, 153 | open |
| 170 | Locate each fabrication finding on the board | CI, PC | board_audit, audit_report, HTML, tests | 71, 158, 159 | open |
| 171 | Replay preview, cancellation and undo sequences | CI, PC | IPC preview, plugin tests | 63, 86 | open |
| 172 | Reconcile the missing +3V3 layer transition on Glasgow | CI, PC | Router clean-up, SES, connectivity, tests | 50, 52, 86 | done 2026-12-17 |
| 173 | Check disclosed fab tiers against the original board rules | CI, PC | router, DRU rules, audit and benchmark reports | 67, 71 | done 2026-12-17 |
| 174 | Run native stages from a saved routing plan | CI, PC | routing_plan, CLI, pair routing, matching, audit | 57, 60, 69, 71, 72 | done 2026-12-20 |
| 175 | Check inferred regions against labels and draw the floorplan | CI, PC | region_infer, placer, CLI, fixtures | 47 | open |
| 176 | Qualify the part-data cache in real runs | CI, PC | part_data, part_data_fetch, CLI, placement | 43, 91 | open |
| 177 | Check inferred branch currents against independent loads | PC, Lee | current_infer, current reports, private corpus | 5, 44, 176 | open |
| 178 | Score missing and full placement on all eight demos | PC | placement_eval, placer, KiCad round trip | 46, 61, 89, 175 | open |
| 179 | Validate thermal placement and the closed loop on routed copper | PC, Lee | thermal_placement, place_route_loop, current and placement evidence | 17, 48, 49, 150, 177, 178 | open |
| 180 | Bound memory for the corridor overlap profile | CI, PC | corridor_profile, profile tests | 12, 31 | open |
| 181 | Check the sequential stop rule on tiled video | CI, PC | router_negotiate, tail_pricing, tiled video | 31, 40, 91 | open |
| 182 | Qualify optional routing modes and audit verdicts on all 29 boards | PC | CLI, routing plans, audit, KiCad round trip | 66, 67, 70, 71, 91, 173, 174 | open |
| 183 | Trace earlier KRT connection losses by physical pad | CI, PC | DSN reader, settlement, connectivity_diff, KRT ledger | 37, 52, 127 | open |
| 184 | External end-to-end layout benchmark adapter for `ai-pcb-layout-boards` | VM, PC | tools, bench sweeps, OTHER_ROUTERS | 49, 65, 68 | open |
| 185 | Add `gpuroute` to the cross-router benchmark harness with backend provenance | VM, PC | other_routers, bench, OTHER_ROUTERS, tests | | open |
| 186 | Verify finished boards against the input circuit, footprints and locks (`--verify-against-input`) | CI, VM | kicad_pcb, board_audit, verify, CLI, tests | 65, 104 | open |
| 187 | Pre-flight rule-coverage check for unmatched `.kicad_pro` net-class patterns and slash mismatches | CI | kicad_pcb, dru_rules, board_audit, CLI, tests | 65, 67, 104 | open |
| 188 | Per-pin loaded power-rail `V_min` sign-off and sense-branch separation | CI, VM, PC | thermal_dc, current_sizing, board_audit, CLI, tests | 45, 117 | open |
| 189 | Whole-channel differential-pair topology, multi-net skew and plug-orientation audit | CI, VM | diff_pair_inspector, length_match, board_audit, routing_plan, CLI, tests | 58, 90, 141 | open |
| 190 | Gerber sliver-erosion connectivity, hole-class rules, fab surcharges and five-fault self-test | CI, VM | board_audit, audit_report, verify, CLI, tools, tests | 147, 158, 167 | open |
| 191 | Post-refill via-antipad plane-slot and same-net etching-sliver audit | CI, VM | board_audit, audit_report, teardrops, CLI, tests | 71 | open |
| 192 | Terminal-aware power-stage polygon bridges and priority-nested multilayer zone families | CI, VM, PC | power_planes, kicad_pcb, routing_plan, board_audit, CLI, tests | 17, 68, 93 | open |
| 193 | Gate-drive and switching-return loop routing and audit | CI, VM, PC | routing_plan, router, board_audit, audit_report, CLI, tests | 57, 71, 140 | open |
| 194 | Physical Kelvin sense-tap and quiet-zone copper topology contracts | CI, VM | routing_plan, router, board_audit, verify, CLI, tests | 67, 71, 188 | open |
| 195 | Ordered repeated-channel placement macros with routed wirelength comparison | CI, VM, PC | placer, region_infer, placement_io, placement_eval, CLI, tests | 46, 61, 125 | open |
| 196 | Switching commutation-loop copper geometry and calibrated partial-inductance audit | CI, VM | board_audit, audit_report, region_infer, CLI, tests | 71, 102 | open |
| 197 | Semantic pin-1 orientation and connector-polarity silkscreen audit | CI, VM | board_audit, audit_report, kicad_pcb, CLI, tests | 65, 71 | open |
| 198 | Schematic-to-board parity and multilayer zone conversion gate | CI, VM | kicad_pcb, kicad_noswig, kicad_roundtrip, board_audit, tests | 65, 186 | open |


### Order of work

Numbers are names, not the order. Since 2026-11-20 the order is a set of waves: every item of a
wave can be worked at once, each in a session of its own, once the items it depends on have
merged. The graph and the lanes are in the two sections after this one, and the rules for working
side by side are in [AGENTS.md](../AGENTS.md). A pull request that completes an item removes it
from this list.

Since 2026-11-21, evening, the priority is speed on the PC (decision 27); on 2026-12-15 Lee also
prioritized **Automatic Power Planes (`17`, `65` [zone slice], `68`)** into Wave 1 alongside the
approved `--wide-batch` default promotion (`64`) and Phase P CPU compute. Where fewer sessions run
than a wave has items, take them in the order the wave lists them.

1. **Wave 1 (active in-progress compute & demo completion closeout):**
   **17** (`W1`–`W3` merged; `W5` post-refill verification awaits item 5),
   **41** (check the 30 open demo connections in `C10` and set the final limits in `C11`),
   **81** (`MC9` recover the synthetic losses and join fragments before timing), and
   **82** (`MC10` Track B passed, Track A needs exclusive IBS measurements).
   (Items 14, 15, 18, 42–49, 53, 55, 61, 64–72, 79, 80, and 85–87 closed `done 2026-12-16`.)
2. **Wave 2 (scoped GPU Phase 2 & Lee's corpus):**
   **83** (`GPU1` Phase 1 MIS engine merged; Phase 2 RX 9070 XT kernel after 81),
   **84** (`GPU2` synthetic screen complete, full routing and exclusive tests remain), and
   **5** when Lee's boards arrive (unblocking 17's `W5` and the real-board evaluation in 84).
3. **Wave 3 (`v0.2` release gate):**
   **20** (`v0.2.0` release after the live plugin check in 7 and a green full gate and release dry run at the proposed tag commit).
4. **Wave 4 (Phase R pre-ship hardening, CLI/plugin, recovery and scaling follow-ups, audited from PRs #1–#252):**
   **92** follows 7 and **93** follows 17. Continue **94** with the lane losses on OrangeCrab
   and Glasgow. **95** follows 81. Continue **96** with solver verification and platform tests.
   Wait for independent labels from 175 before calibrating motor channels.
5. **Wave 5 (Phase S Copperhead feature-parity additions and existing-item follow-ups, audited 2026-12-16):**
   **98** (keep the signal through a narrow gap), **102**, **103**, **106**, **108**,
   **109**, **110**, **111**, **112**, **113** and **115** (only item 115 has an open dependency — item 93
   in step 4; all other Phase S items have no open dependencies and may be taken in parallel at any time).
6. **Wave 6 (Phase T `kicad-pcb-workflow` feature-parity additions and existing-item follow-ups, audited 2026-12-16):**
   **116**, **117**, **118**, **119**, **120**, **121**, **122**, **123**, **124**, **125** and
   **126** (item 118 follows 17 in step 1, item 124 follows 102 in step 5, and item 126 follows 92, 93, 98, 102,
   108, 112 and 115 in steps 4–5; all other Phase T items have no open dependencies and may be taken in parallel at any time).
7. **Wave 7 (Phase U, the 2026-12-16 research round: completion, evaluation, platform, route quality, constraints, verification and scaling candidates):**
   **128**, **129**, **130**, **131**, **132**, **133**, **134**, **135**, **136**, **137**, **138**,
   **139**, **140**, **142**, **143**, **144**, **145**, **146**, **148**, **149** and **162** (inside this step
   135 follows 134, 139 follows 138 and 149 follows 148; 130 follows 82 in step 1
   and 137 follows 20 in step 3 and item 7. Item 147 moves to step 9 to use 167. Fifteen Phase U items have no open dependency and
   can start now. Item 136 can start with the KiCad 10.0.9 reference results. Item 162 follows 136.
   Decision 42 keeps the project on KiCad 10.0.9).
8. **Wave 8 (Phase V, the 2026-12-16 trawl of FYTA and Sculta: how heat enters and leaves the board in the thermal solver, its verification and validation, two fabrication checks and three small practices):**
   **150**, **151**, **152**, **153**, **154**, **155**, **156**, **157**, **158**, **159**, **160** and **161** (inside this step
   151 follows 150, 154 follows 153, and 155 follows 152 and 153; the other nine
   have no open dependency and may be taken at any time).
9. **Wave 9 (Phase W and the fabrication check from Phase U).**
   **163**, **147**, **168**, **169**, **170** and **171**.
   Items 164, 165, 166 and 167 are done. Start 163, 147 or 171 independently.
   Item 168 needs 163. Item 169 follows 152 and
   153. Item 170 follows 158 and 159. Coordinate changes in shared CLI and report files.
10. **Wave 10 (Phase X, PR follow-ups).**
    **175**, **176**, **177**, **178**, **179**, **180**, **181**, **182** and **183**.
    Item 174 is done. Start 175, 176 and 180–182 independently. Item 177 needs 5 and 176.
    Item 178 still needs 175. Item 179 follows 17, 150, 177 and 178.
    Item 183 uses the current pad ledger from 127.
11. **Wave 11 (Phase Y, AI layout benchmark research).**
    **184**, **185**, **186**, **187**, **188**, **189**, **190** and **191**.
    Start 184, 185, 186, 187, 189 and 191 independently. Item 188 follows 117.
    Item 190 follows 147 and 158.
12. **Wave 12 (Phase Z, Cathode electrical-intent and channel-macro research).**
    **192**, **193**, **194**, **195**, **196**, **197** and **198**.
    Start 197 independently. Item 192 follows 17 and 93. Item 193 follows 140.
    Item 194 follows 188. Item 195 follows 125. Item 196 follows 102. Item 198 follows 186.


**The completeness items, in the order to take them** (Lee, 2026-11-22): 14, 15, 36, 37, 38, 39,
40 and 53 are done. Item 41 is in progress. KiCad 10.0.9 found 2,805 of 2,835 connections
and no new DRC violations in `pc/0034`. Five demos are complete. One is `coldfire` (534/534).
Item 41 still needs a route or physical evidence for each of the 30 open connections.

Beside any of it, in a session of its own: **7**, `in progress`: the plugin is merged and checked
against a PCB editor with no screen; outstanding is the check in KiCad's window on the PC (moving
a part and "Re-route selected parts": under 10 s, one undo), whose steps are in the item's section.

Done before this plan: pull requests #1 to #10 (see [ROADMAP.md](ROADMAP.md) and
[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md)), and on 2026-11-18 the handover itself: `AGENTS.md`,
this file and `tests/python/test_briefs.py`.

### Dependency graph

A solid arrow is the table's "depends on": the item at the head cannot be finished before the item
at the tail has merged. A dotted arrow is not a dependency: the two items change the same source
file, so they are not worked at the same time, and the one at the head goes second. Items that are
done are left out. `tests/python/test_briefs.py` fails unless the solid arrows are exactly the
table's dependencies among the items not done.

```mermaid
flowchart LR
  subgraph multicore [Lane: multicore compute]
    i81["81 Recover synthetic losses, join fragments and time RND (in progress)"]
    i82["82 Profile stalls with IBS and decide on AMAC (in progress)"]
  end
  subgraph gpu [Lane: scoped GPU]
    i83["83 Evaluate GPU scoring after MC9 timing (in progress)"]
    i84["84 Route full BGA boards and compare CPU with GPU (in progress)"]
  end
  subgraph hardening [Lane: pre-ship hardening]
    i92["92 IPC plugin live-editor orchestration, native zone commit and async export"]
    i93["93 Power-plane and closed-loop copper escalation hardening"]
    i94["94 Check lane losses, smoothing recovery and GND (in progress)"]
    i95["95 Large-board compute and memory scaling follow-ups"]
    i96["96 Verify solver scaling and calibrate with item 175 labels (in progress)"]
  end
  subgraph copperhead [Lane: Copperhead parity]
    i98["98 Keep the signal through a narrow gap (in progress)"]
    i102["102 Placement intent audit with measured values"]
    i103["103 Connector edge and mating-face rules"]
    i106["106 Metamorphic degradation tests for audits"]
    i108["108 Checker disagreement ledger"]
    i109["109 Canonical board-facts text view for git diff"]
    i110["110 Environment diagnostic report with --doctor"]
    i111["111 Copperhead engine adapter for HyperRoute"]
    i112["112 Designer-parity route survey"]
    i113["113 Harness self-test with noop, gold and rescore"]
    i115["115 Copperhead parity gaps on existing modules"]
  end
  subgraph workflow_parity [Lane: workflow parity]
    i116["116 Audit of foreign copper in power pours"]
    i117["117 Named DC load cases and linear-density current map"]
    i118["118 Checked width repair of kept copper without rerouting"]
    i119["119 Coordinate point query for blockers and via sites"]
    i120["120 Detour outlier audit and optional re-route gate"]
    i121["121 What-if route without optional parts"]
    i122["122 Checked manual pre-routes and box rip-up"]
    i123["123 Pre-run time and memory estimate (--estimate)"]
    i124["124 Assembly heat and screw-access placement audit"]
    i125["125 Bus airline crossing count and equal-part swap"]
    i126["126 kicad-pcb-workflow parity gaps on existing modules"]
  end
  subgraph research_round [Lane: research round]
    i128["128 Off-grid legal pad stubs and compatible access patterns"]
    i129["129 Transactional bounded shove as a repair move"]
    i130["130 Scoped unroutability explanations from window models"]
    i131["131 Bus lane-order alternatives on the 2-layer fb_t2q boards"]
    i132["132 Public large-board corpus"]
    i133["133 External benchmark adapters"]
    i134["134 Variant performance matrix, oracle and sealed hold-out"]
    i135["135 Verified incumbent-plus-variant portfolio and selector"]
    i136["136 KiCad 11.0.0 release-candidate readiness matrix"]
    i137["137 Signed and attested distribution, KiCad PCM package"]
    i138["138 Route-quality report beyond completion"]
    i139["139 Transactional post-route tidy passes"]
    i140["140 Return-via audit at signal layer transitions"]
    i142["142 Coverage ledger for SI, power and manufacturing checks"]
    i143["143 Exact-boundary clearance oracle at 1 nm"]
    i144["144 Cross-machine route-identity matrix"]
    i145["145 Structure-aware fuzzing of the native board reader"]
    i146["146 Static analysis, hardened library and mutation testing"]
    i147["147 Gerber and drill connectivity against IPC-D-356"]
    i148["148 Per-phase peak-memory and endgame retry telemetry"]
    i149["149 Versioned dirty queue with bounded attempts"]
    i162["162 Move to KiCad 11.0.0 when it is released"]
  end
  subgraph thermal_practice [Lane: thermal and practice]
    i150["150 Thermal verification cases"]
    i151["151 Sub-layers through thick dielectric"]
    i152["152 Junction and case nodes from the stored part data"]
    i153["153 Surface loss that depends on temperature"]
    i154["154 Forced air"]
    i155["155 Validation against published measured boards"]
    i156["156 Heat paths per part and thermal what-ifs"]
    i157["157 Local data-sheet folder as a part-data source"]
    i158["158 Drill depth-to-diameter and inside-corner radius"]
    i159["159 Finding-code reference checked against the source"]
    i160["160 One-line errors with the nearest name"]
    i161["161 CI guard against user-home paths"]
  end
  subgraph inputs [Lane: board inputs and review]
    i163["163 Footprint operating power"]
    i168["168 Cross-format routing without an editor"]
    i169["169 Heatsinks and chassis contacts"]
    i170["170 Fabrication finding locations"]
    i171["171 Preview and undo sequences"]
  end
  subgraph followups [Lane: PR follow-ups]
    i175["175 Region labels and SVG"]
    i176["176 Part cache validation"]
    i177["177 Independent branch currents"]
    i178["178 Placement on eight demos"]
    i179["179 Thermal placement on copper"]
    i180["180 Bound corridor profile memory"]
    i181["181 Sequential stop rule at scale"]
    i182["182 Optional modes and audit verdicts"]
    i183["183 KRT losses by pad"]
  end
  subgraph layout_gates [Lane: layout gates and benchmarks]
    i184["184 External ai-pcb-layout-boards benchmark adapter"]
    i185["185 gpuroute harness integration and provenance"]
    i186["186 Input circuit, footprint and lock referee"]
    i187["187 Unmatched net-class pattern and slash check"]
    i188["188 Per-pin loaded V_min and sense separation"]
    i189["189 Whole-channel differential-pair audit"]
    i190["190 Gerber sliver erosion, hole classes and surcharges"]
    i191["191 Via-antipad plane slots and same-net etch slivers"]
  end
  subgraph power_intent [Lane: power intent and channels]
    i192["192 Power-stage polygon bridges and nested zone families"]
    i193["193 Gate-drive and switching-return loop routing and audit"]
    i194["194 Physical Kelvin sense-tap and quiet-zone contracts"]
    i195["195 Ordered repeated-channel placement macros"]
    i196["196 Commutation-loop geometry and partial inductance"]
    i197["197 Semantic pin-1 and connector-polarity silkscreen audit"]
    i198["198 Schematic parity and multilayer zone conversion gate"]
  end
  subgraph later ["Boards, editor, power, release and demos"]
    i5["5 Private boards and current data (blocked)"]
    i7["7 Test one undo in the live editor (in progress)"]
    i17["17 Check refilled power copper on item 5 boards (in progress)"]
    i20[20 v0.2 release]
    i41["41 Account for the 30 open demo connections (in progress)"]
  end
  i7 --> i20
  i7 --> i92
  i17 --> i93
  i81 --> i95
  i93 --> i115
  i17 --> i118
  i102 --> i124
  i92 --> i126
  i93 --> i126
  i98 --> i126
  i102 --> i126
  i108 --> i126
  i112 --> i126
  i115 --> i126
  i82 --> i130
  i134 --> i135
  i7 --> i137
  i20 --> i137
  i138 --> i139
  i148 --> i149
  i150 --> i151
  i153 --> i154
  i152 --> i155
  i153 --> i155
  i136 --> i162
  i163 --> i168
  i152 --> i169
  i153 --> i169
  i158 --> i170
  i159 --> i170
  i5 --> i177
  i176 --> i177
  i175 --> i178
  i17 --> i179
  i150 --> i179
  i177 --> i179
  i178 --> i179
  i117 --> i188
  i147 --> i190
  i158 --> i190
  i17 --> i192
  i93 --> i192
  i140 --> i193
  i188 --> i194
  i125 --> i195
  i102 --> i196
  i186 --> i198
```

**20 December 2026, item 141.** The graph shows 99 unfinished items and 47 dependencies after closing item 141 and removing `i141 --> i189`. Item 189 now has no open dependency and can start.

**20 December 2026, item 166.** The graph shows 100 unfinished items and 48 dependencies after closing item 166 and removing `i166 --> i168`. All three Phase W board readers (`165`, `166` and `167`) are now complete; item 168 waits only on item 163.

**20 December 2026, item 165.** The graph shows 101 unfinished items and 49 dependencies after closing item 165 and removing `i165 --> i168`.

**20 December 2026, item 167.** The graph shows 102 unfinished items and 50 dependencies after closing item 167 and removing `i167 --> i147`, `i167 --> i168` and `i167 --> i190`. Item 147 now has no open dependency and can start.

**20 December 2026, item 174.** The graph shows 103 unfinished items and 53 dependencies after closing item 174 and removing `i174 --> i182`. Item 182 now has no open dependency and can start.

**20 December 2026, item 164.** The graph shows 104 unfinished items and 54 dependencies after closing item 164 and removing `i164 --> i165`, `i164 --> i166` and `i164 --> i167`.

**20 December 2026, item 104.** The graph shows 105 unfinished items and 57 dependencies after closing item 104 and removing `i104 --> i126`, `i104 --> i186` and `i104 --> i187`.

**20 December 2026, Phase Z.** The graph shows 106 unfinished items and 60 dependencies after adding seven Phase Z items (`192–198`) and seven arrows onto `7536b774` (`#346`, which had 99 unfinished items and 53 dependencies). Item 197 has no open dependency.

**20 December 2026, Phase Y.** The graph shows 99 unfinished items and 53 dependencies after adding eight Phase Y items (`184–191`) and seven arrows onto `165cd5e3` (`#293`, which had 91 unfinished items and 46 dependencies). Items 184, 185 and 191 have no open dependency.
Labels identify work in progress and the one blocked item. Unmarked items are open.
Items 41, 94 and 96 now show the remaining work after their partial results.

**2026-12-18, items 91 and 173.** Items 176 and 181 can start. Only item 174 still blocks item 182.

**2026-12-17, item 100.** Item 100 had no open dependencies. Removing it leaves the arrows unchanged.

**2026-12-17, Phase X.** Twelve new items and 14 new arrows bring the graph to 104 unfinished items and 55 arrows. Five new items can start independently.

**2026-12-17, item 88.** Removing 88 and its arrows to 20 and 145 leaves 92 unfinished items and 41 arrows. Item 145 can start. Item 20 still waits for item 7.

**2026-12-17, Phase W.** Nine new items and twelve new arrows bring the graph to 93 unfinished items and 43 arrows. The new input to 147 is the shared Gerber and drill reader (167).

**2026-12-17, release dependencies.** The graph now shows the two open prerequisites already listed in Wave 3 for item 20. Item 7 supplies the live plugin check (`P1`) and item 88 the packaging and CI fixes. That brought the graph to 84 unfinished items and 31 arrows.

**2026-12-16 (night) Phase V added (items 150–161, the FYTA and Sculta trawl):** twelve items are drawn in the new `thermal and practice` lane in step 8, with four arrows (`150 → 151`, `153 → 154`, `152 → 155`, `153 → 155`). The graph then drew 83 items not done and 28 arrows. **150**, **152**, **153**, **156**, **157**, **158**, **159**, **160** and **161** have no open dependency. Item **162** (decision 42, the same night) is drawn in the `research round` lane with one arrow (`136 → 162`): the graph then had 84 unfinished items and 29 arrows.

**2026-12-16 (evening) Phase U added (items 127–149, the ten-track research round):** twenty-three items are drawn in the new `research round` lane in step 7, with ten arrows (`127 → 128`, `127 → 131`, `82 → 130`, `134 → 135`, `7 → 137`, `20 → 137`, `138 → 139`, `88 → 145`, `107 → 147`, `148 → 149`). The graph now draws 71 items not done and 24 arrows. **127**, **129**, **132**, **133**, **134**, **136**, **138**, **140**, **141**, **142**, **143**, **144**, **146** and **148** have no open dependency.

**2026-12-16 consolidated sprint closeout (`main` = `713f881e`):** 28 items closed `done 2026-12-16` (`14, 15, 18, 42–49, 53, 55, 61, 64–72, 79, 80, 85–87`) and are removed from the graph, leaving 48 non-done items (`6` in progress [`7, 17, 81–84`], `41` open [`20, 41, 88–126`], `1` blocked [`5`]) and 14 remaining dependency arrows across five active lanes plus `Later`. The `after negotiation`, `escape`, `KRT parity`, and `live UX and resilience` lanes are 100% complete.

**2026-12-16 Phase T added (items 116–126, `kicad-pcb-workflow` feature-parity trawl):** eleven items (**116–126**) are added in the `workflow parity` lane in step 11. **119**, **120** and **123** have no open dependencies; **116–118**, **121–122** and **124–126** follow their parent modules.

**2026-12-16 Phase S added (items 98–115, Copperhead feature-parity trawl):** eighteen items (**98–115**) are added in the `Copperhead parity` lane in step 10. **105**, **108**, **110**, **111**, **112**, **113** and **114** have no open dependencies; **98–104**, **106–107**, **109** and **115** follow their parent modules.

**2026-12-16 Phase R added (items 88–97, PR #1–#252 shipping-fix audit):** ten grouped pre-ship hardening items (**88–97**) are added in the `pre-ship hardening` lane. **88**, **90** and **97** have no open dependencies (**88** sits in step 5 before **20**'s release tag); **89** and **91–96** follow their parent feature items in step 9.

**2026-12-15 (evening) closeouts & Phase Q added (items 11, 31, 32 done; items 85–87 added):** items **11** (`S13`, #204), **31** (`S14`/`S15`, PR #205 NO-GO on 3rd coarse level), and **32** (`M4`, Lee closeout) are now done and no longer drawn, unblocking **81** (`MC9`) and **83** (`GPU1`) from item 31 (their table `depends on` keeps `31`). Phase Q adds **85** (`P5`) and **86** (`P6`) in the new `live UX and resilience` lane, and **87** (`C12`, `i64 --> i87`) in the `after negotiation` lane. **Automatic Power Planes (`17`, `65` [zone slice], `68`)** are pulled forward into Wave 1 alongside `64`, `79`, and `80`.

**Phase O complete & Phase P added (2026-12-15, items 73–84):** all six Phase O items — **73** (`MC1`, #187), **74** (`MC2`, #190/#194), **75** (`MC3`, #193/#196), **76** (`MC4`, #189 NO-GO), **77** (`MC5`, #200/#201) and **78** (`MC6`, #195/#199/#201) — are done and no longer drawn, along with items **12** (Step S9) and **13** (Step S10). Phase P places **79** (`MC7`, depends on done 77), **80** (`MC8`, depends on done 75), **81** (`MC9`, depends on done 31) and **82** (`MC10`, `i80 --> i82`) in the `multicore compute` lane, and **83** (`GPU1`, depends on done 31) and **84** (`GPU2`, `i55 --> i84`) in the new `scoped GPU` lane. Items 39 (#164) and 16 (#157) were completed on 2026-12-14 and are no longer drawn.

**The KRT feature-parity items (added 2026-12-13, Step K3 / decision K4)** are 65 to 72, drawn in
the `KRT parity` lane: on 2026-12-15 Lee pulled 65 (zone I/O slice) and 68 (Automatic Power Planes)
into Wave 1 alongside 17; the rest (66, 67, 69–72) stay after speed, completeness, v0.2 and items
55–60, and before placement with thermals (decision 40). Read from the left: 56
opens 65 (full native board I/O); 65 opens 66 (partial-span vias), 67 (custom rules, keepouts and
recovery), 68 (native pours and stitching, also waiting on 17) and 69 (single-ended and bus delay
matching, also waiting on 60); 55, 57 and 66 open 70 (dense BGA/QFN escapes and bus corridors); 16,
58, 67 and 68 open 71 (impedance solver, SI/hygiene audits, teardrops and single verdict); and 72
integrates 7, 63 and 67–71 into the whole-board orchestrator, JSON plans and IPC plugin tabs.

**The placement items (added 2026-11-23)** are 42 to 49, drawn under "Later": every file they
name is new, so they are in no lane yet, and they are worked after everything else here
(decision 40). Read from the left: 42 opens the way for 43, 45 and 46, which share no file and
can be worked side by side; 43 leads to 44; 44 and 46 open 47; 44, 45 and 46 open 48; and 49
closes over 47, 48 and item 17, whose widths and pours it needs. Item 36, which gave the one
definition of "off the board" that 42 uses, is done since 2026-11-23 and is no longer drawn
here; Phase L's opening has the placement graph drawn alone and still shows it, for where that
definition came from.

Item 11's opt-in `--global-route` (`src/global_router.hpp`, `src/global_router.cpp`) and PC record
`pc/0004` landed in PR #70; Lee chose connection recovery on 2026-11-23. The original **Done when** still applies.

**The completeness items (added 2026-11-22)** are 36 to 41 with 14, 15 and 29. Read from the
left: 36, 37, 38 and 40 are done. Item 39 opens the way for 14; 14 and 29 open
the way for 15; 41 closes it. Item 39 depends on nothing and is drawn with the phases
after negotiation, whose files it changes beside items 13 and 14 (whichever lands second
adapts, as those two already do). Item 41 is drawn under "Later"
because it owns no file of its own.

Item 9 was done on 2026-11-22 (`pc/0002`, `src/heuristic.hpp`) and is no longer drawn: items 11
and 30 are free of it.

Item 27 was done on 2026-11-22 (the pool; its step 2 a measured no-go) and is no longer drawn:
items 12 and 13 are free of it.

Item 28 was done on 2026-11-23 (its tools merged, no candidate kept) and is no longer drawn.

Item 35 was done on 2026-11-21 (`pc/0001` filed in `bench/history/pc/`, `tools/ab_bench.py` added,
`FULL_BASELINES` moved to the PC series, and the recording pause lifted) and is no longer drawn;
items 9, 10, 14, 27, 29, 32, 33 and 34 are now unblocked on the PC baseline and harness.

Item 32 is drawn with the measurements: its two experiments change the build (`CMakeLists.txt`,
which that lane names for it) and no source file. Item 33 is a measurement too, but its counters are code in `src/router_search.cpp` and a
field of the report (count 1, in pull request #50, is exactly that), so it is drawn in the search
lane. It changes no route and its counters are off by default, so it is worked beside item 9 and
no arrow joins them: whichever lands second merges round the first. Item 34 (large pages) changes
how the grid's arrays are allocated, adds an option to `src/cli.cpp` and a line to the report
saying which allocation was obtained, so it is in the grid lane. **Since 2026-11-21, evening, it
goes first there, ahead of item 10 (the dotted arrow, turned round):** it is small, it changes no
route, and its result is time on the PC, which is the priority (decision 27). Item 10 then adapts
to the allocator item 34 leaves.

Items 13 and 14 both change `src/router_repair.cpp` and are still worked side by side: whichever
lands second adapts to the first (item 14's section), so no arrow joins them.

Item 30 was measured on Lee's PC on 2026-11-22 (PR #74, recorded as not kept and added to
`AGENTS.md`'s ruled-out list) and is no longer drawn.

Item 24 was done on 2026-11-23 (differential study against `pcb-routing` and `fastroute`,
`tools/compare_routes.py`, `bench/sweeps/2026-11-23_item24-differential-study/`) and is no longer
drawn: item 16 is free of it.

Items 22 and 23 were done on 2026-11-20 and are no longer drawn; item 34 on 2026-11-22, and its dotted arrow to item 10 with it. Item 27's third step and the 8-thread
figures of items 12 and 13 are measured on the PC as item 22's sweep was, by the protocol in
item 27.

### Lanes, and what each gap waits for

| lane | files | items, in the lane's order | closes |
|---|---|---|---|
| multicore compute | `src/router_endgame.cpp`, `src/global_router.cpp`, `src/router_negotiate.cpp`, `src/router_cleanup.cpp`, `src/router_search.cpp`, `src/router_repair.cpp`, `src/router_internal.hpp`, `src/cli.cpp`, `bench/sweeps/` | **81**, **82** (Phase O items 73–78 done 2026-12-14 to 2026-12-15; items 79–80 closed 2026-12-16) | RND fragment joins, synthetic losses and M2 timing. Measure stalls with IBS before deciding on AMAC. |
| scoped GPU | `CMakeLists.txt`, `src/router_negotiate.cpp`, `src/router_escape.cpp`, `bench/sweeps/` | **83**, **84** | Check the need for GPU scoring after MC9. Test full BGA routes beyond the synthetic screen. |
| pre-ship hardening | `.github/workflows/release.yml`, `.github/workflows/benchmark.yml`, `tools/check_release_zip.py`, `tools/check_version.py`, `tools/bench_history.py`, `tools/ab_bench.py`, `tools/compare_routes.py`, `tools/connectivity_score.py`, `tools/paired_bench.py`, `tools/placement_eval.py`, `fuzz/fuzz_dsn.cpp`, `docs/DEVELOPMENT_DASHBOARD.md`, `include/kr/kicad_pcb.hpp`, `src/kicad_pcb.cpp`, `src/diff_pair_router.cpp`, `src/diff_pair_inspector.cpp`, `src/diff_pair_tuner.cpp`, `src/length_match.cpp`, `src/board_audit.cpp`, `src/cli.cpp`, `src/existing.cpp`, `src/routing_plan.cpp`, `src/part_data.cpp`, `src/bus_router.cpp`, `kicad_plugin/hyperroute_ipc/`, `src/power_planes.cpp`, `src/place_route_loop.cpp`, `src/current_sizing.cpp`, `src/router_escape.cpp`, `src/escape_lanes.cpp`, `src/router_cleanup.cpp`, `src/router_repair.cpp`, `src/router_endgame.cpp`, `src/router_portfolio.cpp`, `src/heuristic.hpp`, `src/thermal_dc.cpp`, `src/placer.cpp`, `src/region_infer.cpp`, `src/thermal_placement.cpp`, `src/geometry.cpp`, `src/router_grid.cpp`, `tests/test_router.cpp`, `tests/test_geometry.cpp`, `tests/python/test_tools.py` | **92**, **93**, **94**, **95**, **96** | Live editor checks, power planes, escape losses, route recovery, memory use and solver scaling |
| Copperhead parity | `src/router_grid.cpp`, `src/dru_rules.cpp`, `src/routing_plan.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `src/placer.cpp`, `src/placement_io.cpp`, `src/region_infer.cpp`, `src/kicad_pcb.cpp`, `src/page_alloc.cpp`, `src/power_planes.cpp`, `src/cli.cpp`, `tools/bench.py`, `tools/bench_history.py`, `tools/compare_routes.py`, `tools/connectivity_score.py`, `tools/determinism.py`, `tools/kicad_roundtrip.py`, `tools/native_roundtrip_check.py`, `tools/paired_bench.py`, `tools/placement_eval.py`, `bench/corpus/`, `docs/BENCHMARK_HISTORY.md`, `docs/OTHER_ROUTERS.md`, `README.md` | **98**, **102**, **103**, **106**, **108**, **109**, **110**, **111**, **112**, **113**, **115** | Pour costs, placement audits, pre-flight checks, verifier differences, CLI tools and designer survey |
| workflow parity | `src/board_audit.cpp`, `src/audit_report.cpp`, `src/thermal_dc.cpp`, `src/cli.cpp`, `src/router_cleanup.cpp`, `src/current_sizing.cpp`, `src/verify.cpp`, `src/router_grid.cpp`, `src/obstacles.cpp`, `src/router.cpp`, `src/board.cpp`, `src/region_infer.cpp`, `src/existing.cpp`, `src/routing_plan.cpp`, `src/placement_io.cpp`, `src/placer.cpp`, `src/bus_guidance.cpp`, `src/dru_rules.cpp`, `src/power_planes.cpp`, `src/kicad_pcb.cpp`, `tools/visual_report.py`, `tools/compare_routes.py`, `docs/PERFORMANCE.md`, `tests/test_board_audit.cpp`, `tests/test_thermal_dc.cpp` | **116**, **117**, **118**, **119**, **120**, **121**, **122**, **123**, **124**, **125**, **126** | Power-pour intrusion, named DC load maps, checked width repair, point queries, detour/what-if diagnostics, manual pre-routes, assembly audit and bus swaps |
| research round | `tools/gap_report.py`, `src/router_escape.cpp`, `src/router_grid.cpp`, `src/escape_lanes.cpp`, `src/router_repair.cpp`, `src/router_cleanup.cpp`, `src/smooth.cpp`, `src/verify.cpp`, `src/conflict_sat.cpp`, `src/bus_guidance.cpp`, `src/bus_router.cpp`, `src/router_portfolio.cpp`, `src/router_endgame.cpp`, `src/cli.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `src/routing_plan.cpp`, `src/length_match.cpp`, `src/geometry.cpp`, `src/exact_copper_simd.cpp`, `src/kicad_pcb.cpp`, `src/page_alloc.cpp`, `include/kr/router.hpp`, `tools/heldout_corpus.py`, `tools/bench_history.py`, `tools/compare_routes.py`, `tools/determinism.py`, `tools/kicad_noswig.py`, `tools/kicad_roundtrip.py`, `tools/native_roundtrip_check.py`, `fuzz/`, `bench/corpus/`, `bench/sweeps/`, `.github/workflows/ci.yml`, `.github/workflows/release.yml`, `kicad_plugin/hyperroute_ipc/`, `docs/BENCHMARKS.md`, `docs/OTHER_ROUTERS.md` | **128**, **129**, **130**, **131**, **132**, **133**, **134**, **135**, **136**, **137**, **138**, **139**, **140**, **142**, **143**, **144**, **145**, **146**, **147**, **148**, **149**, **162** | The 2026-12-16 research round: why the last connections are open and three ways to close them, a larger and outside corpus, KiCad 11 and signed packages, route quality, two constraint audits, five verification additions and endgame memory and retries |
| thermal and practice | `src/thermal_dc.cpp`, `include/kr/thermal_dc.hpp`, `src/thermal_placement.cpp`, `src/place_route_loop.cpp`, `include/kr/place_route_loop.hpp`, `include/kr/part_data.hpp`, `src/part_data.cpp`, `tools/part_data_fetch.py`, `tests/test_thermal_dc.cpp`, `tests/test_thermal_placement.cpp`, `src/teardrops.cpp`, `include/kr/teardrops.hpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `src/cli.cpp`, `src/routing_plan.cpp`, `src/placer.cpp`, `tools/check_options.py`, `docs/USER_GUIDE.md`, `.github/workflows/ci.yml`, `bench/sweeps/` | **150**, **151**, **152**, **153**, **154**, **155**, **156**, **157**, **158**, **159**, **160**, **161** | The 2026-12-16 trawl of FYTA and Sculta: how heat enters and leaves the board in the thermal solver, its verification and validation, a third part-data source, two fabrication checks, and three small command-line and repository practices |
| board inputs and review | `include/kr/board.hpp`, `src/board.cpp`, `src/cli.cpp`, `src/placement_io.cpp`, `src/place_route_loop.cpp`, `src/thermal_dc.cpp`, `src/thermal_placement.cpp`, `src/verify.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `kicad_plugin/hyperroute_ipc/route_preview.py`, `tests/python/test_route_preview.py`, `tests/` | **163**, **168**, **169**, **170**, **171** | Footprint power, shared import checks, three independent reader modules, cross-format evidence, cooling contacts, finding locations and preview replay |
| PR follow-ups | `src/cli.cpp`, `src/routing_plan.cpp`, `src/region_infer.cpp`, `src/place_route_loop.cpp`, `src/corridor_profile.hpp`, `src/router_negotiate.cpp`, `tools/part_data_fetch.py`, `tools/placement_eval.py`, `tools/tail_pricing.py`, `tools/connectivity_diff.py`, `tests/` | **175**, **176**, **177**, **178**, **179**, **180**, **181**, **182** and **183** | Coordinate shared CLI and report edits. |
| layout gates and benchmarks | `src/kicad_pcb.cpp`, `src/dru_rules.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `src/verify.cpp`, `src/thermal_dc.cpp`, `src/current_sizing.cpp`, `src/diff_pair_inspector.cpp`, `src/length_match.cpp`, `src/routing_plan.cpp`, `src/teardrops.cpp`, `src/cli.cpp`, `tools/other_routers.py`, `tools/bench.py`, `docs/OTHER_ROUTERS.md`, `bench/sweeps/`, `tests/` | **184**, **185**, **186**, **187**, **188**, **189**, **190**, **191** | External fixed-kit layout adapter, `gpuroute` comparator, circuit referee, `.kicad_pro` slash pre-flight, per-pin `V_min` sign-off, multi-net channel skew, Gerber sliver/surcharge checks and antipad plane-slot audits |
| power intent and channels | `src/power_planes.cpp`, `src/kicad_pcb.cpp`, `src/routing_plan.cpp`, `src/router.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, `src/verify.cpp`, `src/placer.cpp`, `src/region_infer.cpp`, `src/placement_io.cpp`, `src/cli.cpp`, `tools/placement_eval.py`, `tools/kicad_noswig.py`, `tools/kicad_roundtrip.py`, `docs/OTHER_ROUTERS.md`, `tests/` | **192**, **193**, **194**, **195**, **196**, **197**, **198** | Power-stage polygon bridges and priority-nested multilayer zone families, gate-drive return loops, Kelvin sense taps, ordered repeated-channel placement macros, commutation-loop inductance, semantic pin-1/polarity silkscreen checks and schematic-parity zone conversion gates |


A lane's items are the numbers in bold. `tests/python/test_briefs.py` fails unless the lanes hold
exactly the items the graph draws in its subgraphs other than "Later", grouped as the graph groups
them, unless every file a lane names is there, and if the order of work puts an item in an earlier
step than one it depends on.

**The report is the one thing lanes share** (read 2026-11-20; items 33 and 34 below). Items 23 and 27, both of wave
1, each add per-phase fields to it: one struct (`PhaseProfile` in `include/kr/router.hpp`), one
JSON writer (`src/cli.cpp`) and one reader (`tools/bench_history.py`). They add different fields,
so this is a merge to make and not a design to agree: whichever lands second merges `main` first
and keeps both sets. Whether the two also meet in `src/router_internal.hpp` was not looked at.
Item 23 landed first: its fields are one nested object (`PhaseProfile::repeats`, `"repeats"` in
the JSON, kept as is by the reader), four `WorkProfile` fields, and in `src/router_internal.hpp`
new `Ctx` members and helpers. In `src/router_negotiate.cpp` it changes call sites only:
`stamp_net`'s two map writes call `add_count` (its `touch` takes the cell's x and y), the history
update calls `add_history`, each is followed by `grid_stamp_.flush()`, and `route_pass` calls
`commit_search_tables()` after `run_batch`. `run_batch` itself is untouched: a search in a batch
is told apart by its clip.

**Items 33 and 34 write to the report too (added 2026-11-21), under the same rule:** each adds
fields of its own, and whichever lands after another merges `main` first and keeps every field
already there. Item 33's count 1 (pull request #50) adds
one nested object, `WorkProfile::legality` (`"legality"` inside `"work"` in the JSON), and its
counts 2 and 3 are to add theirs beside it, not into it. Item 34 is to add what says which
allocation the grid's arrays obtained; its field is not designed yet. Neither changes a field of
items 23 or 27.

The longest chains, which set how soon each gap can close:
- multichannel_mixer 160/160: 36.
- interf_u 200/200 and StickHub 226/226: 39, then 14.
- coldfire 534/534: 37 and 39 (518), then 40 and 15.
- video 1458/1458: 39, 40, 14, 15, then 41; not promised (decision 33).
- The cores: 27, then 12 and 13 side by side.
- video 300 s and coldfire 100 s on the 2-core VM: 9, 11.
- pic_programmer: 27, 12, then 28 (decision 21).
- Speed on the PC with the same output: 35, then 33, 32, 34 and step 1 of 27 side by side.
- Multicore compute utilization (Phase O, MC1–MC6): 64, 73, 74, 75, 76, 77 and 78 (all done 2026-12-15).
- Next-wave compute and scoped GPU (Phase P, MC7–MC10, GPU1–GPU2): 77 -> 79; 75 -> 80 -> 82; 31 -> 81; 31 -> 83; 55 -> 84.
- KRT feature parity: 56, 65, 66, 70, 72 (and 17, 68, 71, 72; and 56–60, 69, 72).
- Placement with thermals: 42, 43, 44, then 47 or 48, then 49; and 49 also waits for 17.
- Items 88 to 91 and 97 are complete. Items 92 to 96 follow their parent items.
- The research round (Phase U, items 127–149): 128 and 131 can use the item 127 ledger. 82, then 130; 134, then 135; 138, then 139; 148, then 149; 147 can now start after 107 and 167; 20 and 7, then 137; 136, then 162 (decision 42). Fifteen Phase U items have no open dependency.
- The FYTA and Sculta trawl (Phase V, items 150–161): 150, then 151; 153, then 154; 152 and 153, then 155. The other nine wait for nothing.
- Board inputs and review (Phase W). Items 164, 165, 166 and 167 are done. Start 163 and 171 independently, then combine 163 with 165, 166 and 167 for 168. Items 152 and 153 enable 169. Items 158 and 159 enable 170.
- PR follow-ups (Phase X). The current and placement checks meet at 179. Item 177 needs 5 and 176. Item 178 needs 175. Items 89 and 91 are complete. Item 179 also needs 17 and 150. The optional modes in 182 can now start after 174.
- Layout gates and benchmarks (Phase Y). Start 184, 185, 186, 187, 189 and 191 independently. Item 117 enables 188. Items 147 and 158 meet at 190.
- Power intent and channels (Phase Z). Start 197 independently. Items 17 and 93 meet at 192. Item 140 enables 193. Item 188 enables 194. Item 125 enables 195. Item 102 enables 196. Item 186 enables 198.

Wave 1 is a session each on its items (decision 20). Where fewer sessions run than a wave has
items, take them in the order the wave lists them.


### Phase A: close out, guard, measure, prepare

### 1. Land the dense-negotiation branch

**Status:** done 2026-11-18

**Why.** `feature/dense-negotiation` holds a finished, measured gain (interf_u 193 to 194/200, 0 new
DRC, PROG- now routes) and the tuning flags. Its own diff against `main` is three files. It builds
and its 107 C++ cases pass (run 2026-11-18).

**Do.**
- A unit test in `tests/test_router.cpp` that reproduces a reverse-only conflict: a path whose own
  vertices are clean but which lies inside a wider net's padded disk. A plain corridor beside a wide
  net does not reproduce it, because negotiation moves the wide net. Make the wide net immovable:
  give it as fixed copper, or pin it between obstacles so it has one legal route.
- Tests for `bar_reverse_conflicts` edge cases: the barred cell is one of the net's own terminals
  (must stay open), the hit is a via on another layer, six rounds exhausted, nothing barred, and the
  generation counter wrapping to zero.
- `--explain-unrouted`: add the reverse check, so a path rejected by it is reported as blocked, with
  the wider net named.
- F10: add the `forbid` array to the per-context byte count in `allocate()`, or state next to it why
  it is left out.
- F9: rows in `README.md`'s option table for `--pres-growth`, `--hist-increment` and
  `--astar-weight`, marked as tuning flags that the sweep found no better setting for.
- The interf_u line in `BASELINES` (`tools/ci_regression.py`): routed floors and expansions.
- History record 0008 with `tools/bench_history.py record`.

**Tests.** As listed; `copper_connected()` on every new router test.

**Done when.** Merged, gate green, interf_u 194/200 by KiCad's count on `main`, other gate boards
unchanged.

**Result (2026-11-18).** The gate run on the 2-core VM with KiCad 10.0.8: interf_u 194/200 by
KiCad's count (/PROG- now routes), 0 new DRC on all seven gate boards, determinism green. Every
gate board's session is byte-identical to `main`'s except interf_u's. interf_u takes 14.6% more
expansions (56.2M to 64.4M), more than the 9% first measured; StickHub's routing is unchanged
but its expansions rose 0.1% (the extra re-searches). Both `BASELINES` lines are updated. The
branch's barring and round loop moved into `src/reverse_bar.hpp`, unchanged in output (sessions
compared with the branch tip on StickHub and interf_u), so their edge cases are unit-tested
directly; the generation wrap now reallocates instead of `std::fill`, which GCC 13 flagged with
a false `-Wstringop-overflow`. The router-level test needed a pinned wide net with more
connections than the thin one, one or two negotiation passes and no repair: with more passes,
negotiation leaves the thin net hugging the wide one, the wide net is the only one with
conflicting vertices, and the endgame removes it instead. F10: only `ctx_[0]` runs penalised
searches, so `forbid` is reserved once from `max_scratch_mb`, not per context. The penalised
passes after clean-up now count towards the "whole-board detour" note, which used to be written
before them. Record 0008 holds the 8 demos.

### 2. Checks that nothing performs today

**Status:** done 2026-11-18

**Why.** Findings F4 to F9 and F13. Each is something the project states and no machine verifies.
The speed items change output on purpose; these checks are what tells an intended change from an
accident.

**Do.**
- F9: a test that every option `src/cli.cpp` parses appears in the usage text and in `README.md`'s
  option table, and the reverse.
- F8: one source for the version. Generate a header from `CMakeLists.txt`'s `project(VERSION)` and
  use it for the usage text and `--version`. In `.github/workflows/release.yml`, fail when the tag
  is not `v` plus that version.
- F7: a cross-platform golden test. Route two or three synthetic boards from `tests/fixtures.hpp`
  and compare a hash of the session text with a stored value. It runs in all three `build-test`
  jobs, so a difference between Linux, Windows and macOS fails. Write the hash without a library
  (FNV-1a is enough) and print the new value on failure.
- F4 and F5: in the `kicad-roundtrip` job, run `tests/python/test_plugin.py` and
  `tests/python/test_tools.py` under `coverage`, with `KR_ROUTER` set, so the live-flow cases run
  where `pcbnew` exists. Fail under the floor of decision 9. Fail if a live-flow case is skipped in
  that job.
- F6: a gate entry for coldfire with `--escape-planner` (decision 7): routed floors by both counts,
  expansions, determinism.
- F13: clean the MSVC `/W4` warnings and turn `KR_WERROR` on for Windows. If that is more than a
  small diff, record the count and leave it advisory.

**Tests.** Each check is shown to fail: break the thing it guards on a scratch commit, record the
failure text in the pull request, and remove the break. Unit tests for the option and version
parsers.

**Done when.** All six are in CI and green, each has been seen red once, and the `kicad-roundtrip`
job finishes inside its 45-minute limit.

**Result (2026-11-18).** All six are in CI and green, and each was seen red on one scratch commit
(reverted in the same pull request, which quotes every failure):
- F9: `tools/check_options.py`, run by `ctest`. It found seven options missing from the README
  table on its first run (`--input`, `--output`, `-h`/`--help`, `--version`, `--verbose`,
  `--no-escape-planner`), so the finding's "every option is in the README" was wrong; they are added.
- F8: `kr/version.hpp` is generated from `project(VERSION)`. `tools/check_version.py --sources`
  found a fourth copy the finding missed, in the session header (`src/ses_writer.cpp`). The release
  workflow's tag check was seen red through a CI step with a wrong tag: a tag can't be pushed from
  a pull request.
- F7: `tests/test_golden.cpp`, three boards. Linux GCC, Windows MSVC and macOS Clang give the same
  three hashes; a macOS-only extra space in the session turned macOS alone red. Review asked for
  the verifier and `copper_connected()` on these boards too, which found a bug in the helper: it
  counted each layer's shape of a through-hole pad as separate copper, so a net routed on one
  layer failed it. A plated pad is now one conductor; the helper moved to `tests/route_checks.hpp`
  with its own regression test.
- F4 and F5: the live flow runs in `kicad-roundtrip` (`KR_REQUIRE_LIVE=1`); Python coverage is 89%
  there against the 80% floor of decision 9. The rest of the way to Lee's 90% is the wx dialog in
  the plugin's `Run()`, which no headless job reaches; item 7 replaces that plugin. The step runs
  last with `if: always()`: the red round showed that, placed first, its failure skipped the gate.
- F6: coldfire with `--escape-planner`, `PLANNER_BASELINES` in `tools/ci_regression.py` (539/542,
  KiCad 530/534, 236,854,861 expansions) and a determinism run. In the `kicad-roundtrip` job it
  took that job from about 10 minutes to 16 min 54 s on one run and 25 min 7 s on the next (runner
  speed: KiCad's install alone took 4.5 and 7.0 minutes), so by decision 7 it moved to a weekly
  workflow of its own, `.github/workflows/planner-gate.yml`, which also runs by hand and on a pull
  request that edits it. It was seen red in `kicad-roundtrip` before the move.
- F13: the Windows `/W4` build had no warnings, so `KR_WERROR` is on for all three platforms.

### 3. Per-phase profile, round-trip timing and a thread sweep

**Status:** done 2026-11-18

**Why.** Every speed item needs a number to move. The report has totals only. We cannot say where
video's 913 s go beyond "about 85% is A*".

**Do.**
- In `RouteResult` and the JSON report, per phase (setup and static build, escape planning, each
  negotiation pass, endgame, second chance, repair, clean-up, verify, smoothing): wall seconds,
  expansions, searches, coarse expansions. Seconds inform; expansions stay the gated measure.
- `--profile-searches N`: the N most expensive searches with net, phase, window size, expansions,
  path length, and whether a corridor was used.
- Counters for where time outside A* goes: stamping, conflict counting, exact edge checks, via
  checks.
- Parallel accounting per pass: batches, mean batch size, nets rerouted alone after clipping, and
  the share of expansions that ran inside multi-net batches.
- `tools/bench.py`: record the round-trip stages separately (DSN export, route, SES import, DRC),
  and `--threads 1,2,4,8,16` to sweep one board.
- `tools/bench_history.py`: carry the phase table into records and the page; old records still
  render (schema 2, with schema 1 still parsed).
- A new page `docs/PERFORMANCE.md`: the baseline profile for all 8 demos, StickHub-rules and
  interf_u-rules.

**Tests.** Phase sums equal the totals; counts identical for 1 and N threads; old history records
still render; the report schema is covered by a CLI test.

**Done when.** The baseline is recorded and the page answers three questions with numbers: which
phase dominates on coldfire and on video, what fraction of negotiation ran in parallel, and what
share of an end-to-end run on a small board is KiCad export, import and DRC. The thread sweep on
Lee's PC is recorded, or recorded as not yet run (decision 2).

**Result (2026-11-18).** The profile is in the report (`phases`, `work`, `top_searches`, and the
grid's `grid_nx`/`grid_ny`), `-v` prints it, and `--profile-searches N` lists the costliest
searches. `tools/bench.py` times export, route, import and DRC apart and sweeps `--threads`;
`tools/bench_history.py` writes schema 2 (record 0009 is the first) and still renders schema 1.
Routing is unchanged: every count matches record 0008 and the gate. The answers, in
[PERFORMANCE.md](PERFORMANCE.md):
- Negotiation is the largest phase on coldfire and video, at 52% and 53% of the expansions; the
  rest is mostly second chance (28%) on coldfire, and the endgame (21%) and second chance (17%)
  on video.
- Only 24% of video's negotiation expansions ran in batches of two or more nets (coldfire 5%):
  batches average 1.43 and 1.26 nets. That caps negotiation's thread speed-up at 1.3x on video
  with today's grouping, so item 12's 5x at 8 threads needs batching changed first. The VM sweep
  on interf_u gave 1.0x at 2 threads.
- KiCad's export, import and DRC are 94% of an end-to-end run on ecc83-pp, 50% on
  complex_hierarchy and 12 to 26% on the other small demos.
- Also found: the costliest searches are whole-board searches after negotiation, and 12 of the
  20 listed fail, some identically more than once (input for item 13); on the rules boards exact
  edge checks make an expansion about 12x dearer (StickHub-rules: 250 s).

The thread sweep on Lee's PC is not yet run (decision 2): this session reached the PC but had no
folder connected to it. The command is in PERFORMANCE.md; it can share a linked session with
item 7's GUI check.

### 4. Split `router.cpp`

**Status:** done 2026-11-18

**Why.** One class of 3,356 lines in one file. Items 6 to 16 all change it. Splitting first keeps
their diffs reviewable and lets two sessions work without colliding.

**Do.** A pure move: `router_grid` (grid choice, static stamping, via classes, terminals),
`router_search` (A*, corridors, connection routing), `router_negotiate`, `router_endgame`,
`router_repair`, `router_escape`, `router_cleanup`, with shared state in an internal header. Keep
`Ctx` and the shared maps in one place with their threading rules written next to them. Update
`docs/ARCHITECTURE.md`.

**Tests.** None changed except includes.

**Done when.** Sessions byte-identical and expansions equal on all 8 demos before and after; item
2's golden test unchanged; coverage not lower.

**Result (2026-11-18).** `GridRouter` is defined once in `src/router_internal.hpp`, with the
threading rules at its top (what a worker may write, what is frozen while a batch runs, and the
atomic exceptions). Its member functions are split over `router.cpp` (the run, its phases, the
profile, export and `--explain-unrouted`), `router_grid`, `router_search`, `router_negotiate`,
`router_endgame`, `router_repair`, `router_escape` and `router_cleanup`. Bodies moved verbatim;
helpers of a few lines stay in the class. Two decisions:
- The endgame was inline in `negotiate()`. Its conflict-settling loop and the second-chance lambda
  became the members `settle_conflicts` and `second_chance`, with their counters in an
  `EndgameTally`, so that `router_endgame.cpp` exists. That is the only change that is not a move.
- The A* helpers that `search_window` calls (`edge_blocker`, `exact_ok`, `via_check`, the
  occupancy tests) sit in `router_search.cpp` with it, so they can still be inlined there.

Checked: on all 8 demos the sessions are byte-identical to `main` (`d51f4a7`), with the same
expansions, searches, per-phase work and counters, and 0 new DRC violations (record 0010). The
golden test and all 133 `ctest` cases pass; `tools/ci_regression.py` and `tools/determinism.py`
pass on the CI gate's boards, rules boards included. Time is unchanged within noise: an
interleaved A/B, four runs each, gave interf_u a median of 41.5 s against 42.4 s and pic_programmer
5.76 s against 5.83 s. Line coverage of `src` and `include`: see the pull request.

**Follow-up review (2026-11-19).** A second review of #16 found the move and the two new members
faithful to the code they replaced, and the threading rules true of the code. Three things were
fixed. No test reached the endgame's third step: keep a net's clean connections and drop the rest
(`seed_state`). That step runs when a time limit or a cancel cuts the endgame short;
`router_endgame.cpp` was the router's least-covered file in CI (88% of lines). A test now cancels
a run as the endgame starts and checks that the conflicting nets are trimmed, legal and
connected. The header's file map and `README.md`'s layout row now name `router_incremental.cpp`
(item 6). The header's list of state frozen during a batch now includes `batch_seeds_`, which
workers read. No routing change, so no benchmark record.

### 5. Lee's boards as the second corpus

**Status:** blocked

**Why.** Finding 4 of the reassessment. Its results may reorder items 10, 15 and 17.

**Do.** The tooling was built by item 25 on 2026-11-19, so what is left starts with putting the
boards in a folder:
- `python3 tools/corpus.py manifest DIR --keep-pours BOARD...` (name the boards to route with
  their pours kept), then `python3 tools/bench.py --router build/hyperroute --boards DIR
  --route-timeout S --json run.json -- --time-limit-s S`, then
  `python3 tools/bench_history.py record run.json --series lee-boards ...`. The manifest gives
  the rule notes; [BENCHMARKS.md](BENCHMARKS.md#a-corpus-of-your-own-boards) has the details.
- Once real classes are known, decision 15: the stand-in is made with them
  (`tools/rule_corpus.py OUT --stand-in --power-widths MM,MM --hv-clearances MM,MM`) and recorded
  as a series of its own (a set with other figures is another set, not a next run of
  `synthetic-hv`).
- Per board, beyond what the run records (routed count, time, new DRC, rule notes): add
  `--explain-unrouted` to the `bench.py` command for a table of each pad left and why; the
  comparison with Lee's own routing (vias, track length, and the connections each leaves open)
  is in every run's output and record where the board comes routed. Both are in the tooling
  since 2026-11-20 and have been run on synthetic boards only.
- A findings section in `docs/BENCHMARKS.md`: what failed and which item covers it.

**Tests.** Item 25's; none new unless a board needs a tool change.

**Done when.** Every board round-trips with 0 new DRC, results are recorded, and each gap is mapped
to an item or added as a new one. Blocked on decision 1.

**First board, 2026-11-24 (roadmap step 31).** Lee's first private board ran on
HyperRoute `d9a879a` with the project's own harness. Each configuration ran once, on the PC
under load. At the 1,800 s limit both variants finished early. KiCad counted 309 open
connections and zero DRC findings for A. B kept escape copper and left 247 open with 144
dangling findings. Every run cut a core island and missed the board's acceptance rule.
The project's earlier report gives 103 open for its control router.
[Trial results](../bench/sweeps/2026-11-24_item5-private-board-1/README.md).

The probe confirmed joins to kept copper on four nets (item 6). Across the five runs the
verifier removed 20 to 41 nets for via-hole spacing. How many a search change would recover
is unknown. The scratch budget limited this grid to one worker (items 12 and 31).
Congestion remains under items 14, 15 and 39. A net-specific keep-out on one layer and a
different-net hole rule are gaps near item 17. Differential-pair routing and length matching
remain outside the plan. Item 5 stays open pending the corpus decision and the remaining boards.

### Phase B: iteration workflow

### 6. Incremental routing in the engine

**Status:** done 2026-11-19

**Why.** Finding 3. This is the item that makes a re-route take seconds.

**Do.**
- **Connectivity from existing copper.** At start, build each net's connected groups from
  `fixed_wires`, `fixed_vias` and pads (union-find with exact geometry). Connections already made
  count as routed and are reported as `connections_existing`.
- **Existing copper as tree.** The grid cells on a net's fixed copper become terminals of their
  group, as `add_escape_terms` does for escape stubs, so a new connection may join an existing track
  part-way. Generalise that code; do not write it twice.
- **Modes.** `--incremental` (the default when the DSN has wiring), `--only-nets <list|@file>`,
  `--only-parts <refs>`, `--reroute-nets <list>`.
- **Stale copper.** `--drop-dangling` removes a net's existing segments that no longer reach a pad,
  walking back from the dangling end to the first junction. The SES writer omits what was dropped
  and the report lists it.
- **Cost that scales with the change.** Use item 3's numbers. If static build dominates a small
  re-route on a large board, build the grid over the bounding region of the nets to route plus a
  margin, widening on failure.
- Fixed nets never move in this item. Moving neighbours on request is item 14's machinery.

**Tests.** Connectivity through tracks, vias, T-junctions and pad overlaps; a half-routed net gets
only its missing connection; joining part-way along a fixed track; dangling removal stops at
junctions; an existing track that violates clearance is reported, not kept silently. Round trip:
route coldfire fully, move one part, re-route.

**Done when.** After moving one part on coldfire, the re-route finishes in under 10 s on the 2-core
VM with 0 new DRC, untouched nets byte-identical in the session, and no more unrouted connections
than the full route had. A gate entry holds this.

**Result (2026-11-19).** Met. On the 2-core VM, coldfire routed by this branch, C105 moved 1.5 mm
and re-routed with `--only-parts C105 --drop-dangling`: 0.78 s (1,760 expansions), 0 new DRC
violations, 18 unrouted connections as after the full route (20 on the moved board), every net
without a pad on C105 the same numbers in the session as in the DSN, and in KiCad the same
tracks to within 0.3 µm (KiCad's DSN rounding, below). Before this item the same re-route took
380 s and left more unrouted than the full route. Three harder moves on coldfire (C110 by 4 mm,
the 16-pin U202 by 3 mm, Q101 by 2.8 mm) took 0.6, 2.9 and 1.2 s and also passed every check;
U202 ended one connection better than the full route.
- What was built: `src/existing.cpp` (which pads existing copper joins, by exact geometry;
  `--reroute-nets` and `--drop-dangling` removal) and `src/router_incremental.cpp` (a group's
  pads join the tree together; its copper's grid cells are terminals, so a connection may join a
  track part-way; the routed count is pads less parts). Options `--incremental` (on when the DSN
  has wiring), `--no-incremental`, `--only-nets`, `--only-parts`, `--reroute-nets`,
  `--drop-dangling`; report fields `connections_existing`, `nets_not_selected`,
  `removed_copper`, `existing_violations`. Not done as the plan asked: the escape stub code was
  not generalised. The rule is the same (a cell whose centre is on the copper, where the net's
  track fits), but an escape adds the cells of its planned path, not every cell on its copper,
  so moving it onto the new loop would change the planner's routes (and its gate baseline).
- Cost scaling: not needed. The static build is 1.2 s on coldfire, and the whole re-route of
  every incomplete net (no `--only-parts`) 3.9 s.
- Gate: `tools/incremental_check.py` (route, move a part, re-route, check with KiCad) runs on
  pic_programmer (Q1 moved 3 mm, 0.19 s) in the `kicad-roundtrip` job, and on coldfire weekly in
  `incremental-gate.yml`. It compares DRC violations by place, not by item UUID: importing a
  session gives every track a new UUID.
- Unchanged where there is no wiring: the 8 demos route byte-identically to `main` with equal
  expansions (record 0011), the golden test is unchanged, and the gate and determinism pass.
  Incremental runs are deterministic too (coldfire moved, with and without `--only-parts`).
- Found: KiCad's DSN export writes about six significant digits, so existing copper more than
  100 mm from the origin moves by up to 0.5 µm in any DSN round trip. That is KiCad's; the session
  repeats the DSN exactly.
- Not done: existing copper is never moved (item 14), so a part moved onto another net's track
  leaves that short, reported in `existing_violations`. The plugin's modes are item 7.

### 7. Plugin on the IPC API, with incremental modes

**Status:** in progress

Landed on 2026-11-19 with the GUI check on the PC outstanding (see **Result** below).

**Why.** Finding 5, F1 and F2. The plugin is how Lee uses the router, and it has never been checked
in the GUI.

**Do.**
- **First, decide how the board reaches the router on KiCad 10** (F1: its IPC API cannot export).
  Try in this order and record the result in `docs/USER_GUIDE.md`:
  1. the IPC plugin's own process imports KiCad 10's `pcbnew` to export the saved board, as
     `tools/kicad_roundtrip.py` does now (check that the plugin's interpreter can import it);
  2. the plugin builds the DSN from the board objects the IPC API returns (pads, outlines, rules);
  3. a native `.kicad_pcb` reader (large; only if 1 and 2 fail).
  Whatever is chosen is a module shared with item 18.
- A new IPC plugin (`plugin.json` manifest, `kicad-python`) beside the SWIG one, which stays until
  KiCad 10 support ends.
- Actions: **Route unrouted**, **Route selected nets**, **Re-route selected parts** (drops their
  dangling tracks, then routes), **Explain unrouted** (a table; choosing a row selects the pad).
- Results arrive as one undo step. Cancel keeps what is routed. Progress shows the phase and the
  nets in conflict.

- Offer item 63's route preview through the IPC plugin alongside the direct routing actions.

- Raise Python coverage of `tools` and `kicad_plugin` to Lee's preferred 90% (decision 9): the gap
  left by item 2 is the old plugin's wx dialog.

**Tests.** The `tests/python/test_plugin.py` pattern with the API mocked; a headless IPC test in CI
if KiCad's API server runs there (verify before relying on it).

**Done when.** In KiCad 10.0.9 on Lee's PC, move a part on one of his boards.
Select "Re-route selected parts". The operation must take less than 10 seconds.
One undo step must restore the board. Lee or an agent with access to the GUI can do this check.
Keep the item `in progress` until the check passes.

**Public rehearsal on Windows (2026-11-23).** The KRT corpus contains a routed board with a
matching project, `fb_t2q_human`. KRT cut this memory-bus bench from hvwyl's Allwinner H3/DDR3
design. Its designer routed the bus. Use a disposable copy of both files. KiCad 10.0.8 reads
1,252 straight tracks, 68 arcs and 119 vias. R5 starts at (141.53, 58.81) mm on F.Cu. Pad 1
has one attached track on DU1_ZQ. The board and project retain their
[corpus provenance](../bench/corpus/krt/README.md).

The IPC plugin was installed on the PC for this check, with the router built from `9557422`.
The PCB Editor opened the working copy. Its unsaved IPC snapshot matched the starting copper
and R5 position, and the installed export helper wrote a DSN. The desktop-control connection
was unavailable. Use the orange toolbar button as in steps 4 and 5 below. Record the click-to-message time and
the reported additions and removals. Compare all copper, including arcs and vias, against the
post-move state after one Undo, and check that R5 stays at the moved position. The timing and
Undo result are outstanding. The acceptance check uses a separate local working copy on the PC.

**Result (2026-11-19).** Landed, not done: the **Done when** needs KiCad's window on the PC and was
not attempted. What exists, and how far each part was checked:
- **How the board reaches the router (F1), decided: option 1, in a helper process.** The plugin's
  interpreter was tried first, as the plan asks. In a plain virtual environment `import pcbnew`
  fails; in the environment KiCad 10.0.8 itself builds for the plugin on Linux it works, because
  KiCad makes it with `--system-site-packages` (read in its `pyvenv.cfg`, and run). The plugin
  relies on neither: `kicad_plugin/hyperroute_ipc/hr_bridge.py` exports the DSN and is run with
  the first interpreter that has the module (an override, the environment's base, the plugin's
  own, the Python beside KiCad's programs, the usual places). Windows and macOS: not run.
  Option 2 (a DSN from the API's objects) and option 3 (our own board reader) were not built.
  The record, with what was read where, is in [USER_GUIDE.md](USER_GUIDE.md), "How the board
  reaches the router on KiCad 10".
- **F1 and F2, re-read on 2026-11-19** in KiCad's developer documentation. F1 stands ("For
  Add-on Developers": plotting, exporting and use without the editor arrive in KiCad 11; run
  here: `kicad-cli` 10.0.8 has no Specctra export). F2 is firmer than recorded: the page on the
  SWIG bindings now says the plan is to remove them in KiCad 11.0, and a KiCad forum thread of
  September 2026 reports the 10.99 Windows nightlies without them and without a bundled Python.
  So option 1 ends with KiCad 10, as item 18 already assumes.
- **The module shared with item 18** is `tools/session_copper.py`: it reads a session and its
  DSN as text and gives the tracks and vias to add and to remove, with no `pcbnew`. It is the
  reading half of item 18's "writer for tracks and vias". The export still needs `pcbnew`
  (`tools/kicad_roundtrip.py`, as before), so item 7 gives item 18 nothing new on that side.
- **The plugin**: four actions (Route unrouted, Route selected nets, Re-route selected parts,
  Explain unrouted) in `kicad_plugin/hyperroute_ipc`, beside the SWIG plugin, which is
  unchanged in behaviour. It asks KiCad for a copy of the board (the user's file is not
  saved), applies the result as one commit, cancels through `--cancel-file`, and shows the
  phase and the nets in conflict from the router's `--progress` lines, which were already
  machine-readable: the router needed no change.
- **Checked against a real KiCad 10.0.8 PCB editor with no screen** (Xvfb, the API server on;
  `tools/ipc_headless_check.py`, on pic_programmer, 2-core VM, alone on the machine): Route
  unrouted added 223 tracks and vias in 1.6 s (86 of 86 connections); the board is track for track what KiCad's own import of the
  same session gives, with no new DRC violation and as many unconnected (1, below); one undo restored the stripped board exactly
  and one redo the routed one. With Q1 moved 3 mm and selected, Re-route selected parts took
  0.7 s from start to commit, with no new DRC violation, no net without a pad on
  Q1 changed, and one undo restoring the moved board. Explain unrouted changed nothing. The
  `kicad-roundtrip` job now runs this check; a KiCad whose API cannot be reached fails it.
- **Seen in KiCad's window under Xvfb, once, by hand**: KiCad 10.0.8 found the plugin in its
  plugins folder, built its environment, and listed the four actions under Preferences > PCB
  Editor > Plugins. Without icons no toolbar button appeared; with them the two buttons did.
  With the board stripped through the API, a click on the green button (sent by `xdotool`)
  made KiCad start the action in the environment it had built: 86 of 86 connections about
  1.6 s after the click, and one undo took the 223 tracks and vias back. No window of the
  plugin opened there (no wxPython loads on the VM); its messages went to the log.
- **Coverage** of `tools` and `kicad_plugin`: 96% measured on the VM with the live flows and the headless check run as CI runs them (89% before); CI's floor stays at 80% until Lee raises it. The SWIG plugin's dialog, the gap
  decision 9 names, is now run with stand-ins for `pcbnew` and `wx`.
- **Found**: `kicad-python` 0.8.0 cannot read footprints from KiCad 10.0.8 through its own
  classes (it fails on `ReferencePoint`), so the plugin reads them as raw messages. A zone
  refill through the API is an undo step of its own, so the plugin leaves the refill to the
  user (key B) to keep its promise of one. With `KICAD_DOCUMENTS_HOME` set, KiCad 10.0.8
  looks for IPC plugins in `<that>/kicad/10.0/plugins`. Moving a footprint through the API
  does not move its pads; the check moves both. On pic_programmer with its GND pour kept, one
  GND pad stays unconnected to the pour after routing, through the plugin and through KiCad's
  own import alike: a matter for item 17, not the plugin.
- **Review (Codex, two threads, both valid and fixed, 2026-11-20).** A result was applied even
  if the board had been edited in KiCad while the router ran (the plugin's dialog is in its own
  process and does not stop editing): `LiveBoard.fingerprint()` now digests footprints, tracks,
  arcs, vias, zone outlines and shapes (not a pour's fill) before the copy is saved and before
  applying, and a changed board gets no result. A small window remains between that check and
  the commit; the rules and net classes are not compared. And a pad with a repeated number
  could not be selected from Explain unrouted: the plugin now names pads as KiCad's DSN export
  does (`MP`, `MP@1`, `MP@2`... in pad order, read in KiCad's `specctra_export.cpp`; mounting
  holes and pads with no copper take no name). Also fixed: the headless check's socket URL on
  Windows (`build-test (windows-latest)` failed on a backslash).
- **Second review (Copilot thirteen threads, Codex two, 2026-11-20), after `main` was merged
  in.** Fixed, each with a test: the session reader took `(network_out` or `(wiring` inside a
  quoted net name such as `"Net-(network_out 1)"` for the section, which made existing copper
  look removed (sections are now found outside strings, the header's lone quote handled);
  copper with no net, or on a net the network does not list, read as removed although the
  router keeps it; session numbers were rounded half-to-even against the writer's `llround`;
  a removal the board does not hold, or one several different tracks or vias match (width,
  via size), now stops the whole result instead of being noted while the additions went in;
  the match tolerance grows with the coordinate (KiCad's six significant digits); a working
  folder that is the board's own is refused before anything is saved; "unchanged" is said only
  when KiCad confirmed the rollback; "One Undo" only when something changed; the fingerprint
  also covers board text and each net's net class; the router's stderr is read as UTF-8 and
  its reader always ends; `ipc_headless_check.py --out` must be empty, its own, and not hold
  the board; the Linux plugin folder is `~/.local/share/kicad/10.0/plugins`. Not covered: the
  custom rules and Board Setup's other limits changed during a run (KiCad's API does not give
  them).
- **Follow-up to findings left open when #31 merged (2026-11-20).** Fixed, each with a test:
  `(resolution` inside a quoted string, such as a board file named `x (resolution um 1).kicad_pcb`
  (both files carry the name), no longer sets the scale; an addition that cannot be made (a net
  or layer the board does not have, a via whose size the session does not give) now stops the
  whole result, as an unmatched removal does, instead of the rest going in with a note; and a
  `wx.App` that ends the process (`SystemExit`) falls back to the log as any other failure to
  open a window does. **Known and not fixed:** the DSN export runs in the plugin's one thread,
  so the progress window does not repaint and Cancel is not read until the export returns (it
  is bounded by a 600 s limit; how long it takes was not measured). Moving it to a worker
  needs the window, which has never been opened: it belongs with the GUI check below.
- **Not done, and why.** The plugin's windows (progress, messages, the table and its row
  selection) have never been opened: no wxPython loads on the VM, so they are tested with a
  stand-in `wx` only. Nothing was run on Windows or macOS. No board of Lee's was used.

**Outstanding: the GUI check on the PC** (Lee, or a session with computer use there). Exact
steps:
1. Build or download the router and the plugin zip for Windows. Copy the zip's `hyperroute_ipc`
   folder to `Documents\KiCad\10.0\plugins\hyperroute_ipc` (create `plugins` if it is not
   there). From the clone instead: copy `kicad_plugin\hyperroute_ipc`, then copy
   `tools\kicad_roundtrip.py`, `tools\session_copper.py` into it and `hyperroute.exe` into its
   `bin` folder.
2. Start KiCad 10. Preferences > Preferences > Plugins: tick **Enable KiCad API**; the line
   under the interpreter path should say "Found Python ..." and "Listening at ...". OK.
3. Open the PCB editor on a copy of one of your routed boards. Wait for the plugin's
   environment (the first time it downloads `kicad-python` and wxPython). Expect two new
   buttons at the right end of the top toolbar: green (Route unrouted) and orange (Re-route
   selected parts). Preferences > PCB Editor > Plugins lists all four actions; tick **Show
   Button** there for the other two if you want them.
4. Move one part a few millimetres, leave it selected, and press the orange button. Expect a
   progress window (phase, then "Negotiation pass N: M nets in conflict"), then a message
   "Routed X of Y connections ... Added N tracks and vias, removed M. One Undo takes all of it
   back." Time it from the click to the message: under 10 s is the bar.
5. Press Ctrl+Z once. Expect the new tracks gone and the removed ones back, with the part
   still where you moved it. (A second Ctrl+Z undoes the move.)
6. Also worth a minute each: the green button on a board with unrouted connections, Cancel
   during a long route (what was routed stays), and Explain unrouted (enable its button):
   choosing a row should select that pad.
7. If something fails: a message naming the interpreters tried means `pcbnew` was not found
   (set `HYPERROUTE_KICAD_PYTHON` to KiCad's `bin\python.exe` and restart KiCad); no window
   at all means wxPython did not load (the text is in `%TEMP%\hyperroute-ipc.log`). Either
   way, report the message or that file.
The item is done when steps 4 and 5 hold on one of Lee's boards.

### Phase C: CPU speed

Each item says whether output must stay identical. Where it may change, the pull request updates the
gate baselines and item 2's golden hashes, and shows before and after per board.

### 8. A* memory layout and heap, with identical output

**Status:** done 2026-11-19

**Why.** About 1.7M expansions per second per thread. Each neighbour visit reads roughly ten
separate full-grid arrays, each a likely cache miss, and each pop derives x, y and layer by integer
division.

**Do (candidates; item 3's profile chooses the order).**
- Pack per-search node state into one 16-byte record (g, parent, generation, direction).
- Pack the read-only per-node data the inner loop needs into one record, and the negotiated data
  (count, margin count, history) into another.
- Carry x, y and layer in the heap item, or decode with precomputed reciprocals.
- A 4-ary heap with the same total order (f, then node index), so the pop sequence is unchanged.
- Fold the `goal`, `term` and `neck` generation tests into one flag byte per node per net.
- Prefetch neighbour records on pop.
- Measure `-O3` against `-O2`, link-time and profile-guided optimisation for the release build.

**Output.** Identical. Anything that changes rounding is out of scope.

**Tests.** Existing suite; the golden test; the determinism tool.

**Done when.** At least 1.8x expansions per second, single thread, on interf_u and video; sessions
byte-identical and expansions equal on all 8 demos; both sanitizer jobs green.

**Result (2026-11-19).** The 1.8x was not reached. Output is identical; the speed-up is 1.31x
on interf_u and 1.25x on video, single-threaded:
- interf_u, the whole route: 30.2 s to 23.1 s (interleaved A/B against `main`, 3 runs each).
- video, a fixed deterministic slice (one negotiation pass, no repair, no clean-up): 622 s to
  497 s; 1.36x in negotiation (1.84 to 2.49 M expansions/s), 1.24x in the endgame and second
  chance. Not interleaved: the VM drifts by about 10% between runs.
- With two threads the gain is larger: all 8 demos 1468 s to 887 s (record 0012; interf_u
  1.79x, coldfire 1.62x, video 1.67x), presumably because the packed records cut the memory
  traffic two threads compete for. Not interleaved either.
- Identical: sessions byte-identical and expansions and searches equal on all 8 demos, the
  golden test unchanged, the gate and determinism pass, and the video slice's session matches
  byte for byte.

What was built, each measured on its own on interf_u (single runs, so each figure is approximate):
- The open list as one 64-bit key per entry (f's bits mapped to an unsigned order above the node
  index) in a 4-ary heap (1.12x), its pop branchless (1.11x), then a radix heap with a small exact
  4-ary heap for keys pushed below the last pop (1.08x). Any exact priority queue pops the same
  sequence for a total order; `tests/test_astar_heap.cpp` checks both against `std::push_heap`.
- A node's search state in one 32-byte record (cost, parent, direction and the seen, terminal,
  goal, neck and tree marks: the plan's "fold the generation tests"), and the via memo and
  own-via mark in one record per cell. Little on interf_u, whose grid mostly fits in cache.
- Node decode without division (Lemire's exact multiply-high), checked exhaustively for small
  indices and at random for the rest.
- The via disk's occupancy max split by mode: a straight max with sharing (6% in negotiation).

Measured and not kept: prefetching the next node's rows (2%, within the noise); scanning the via
disk by runs of cells (no change); LTO (no change); `-O2` against `-O3` (the same); PGO (9.5% on
interf_u, none on video, and a training run in the release workflow on three platforms, MSVC's
different; not adopted).

Why the rest is out of reach without changing output: the open list is still about a quarter of
the A* loop, because stale entries stay (a decrease-key heap would change which nodes the 1e-4
stale tolerance lets be expanded twice). The parent-chain walk for nearby own vias is about
10% (caching the via ancestors is exact only if no node is re-parented after its children were
reached, which float rounding doesn't guarantee). The via occupancy max is about 13%. The
rest is cache misses on neighbours. Larger gains need fewer expansions, which is item 9.
Not done: the read-only and negotiated per-cell records (estimated at 5% at most from the
profile), and caching Prim's pad distances in `route_net_from` (`hypot` is 3% on video; exact,
but it rewrites the loop item 6 rewrote, so it waited for #17 to merge; it is now part of
item 23).

### 9. Obstacle-aware heuristic

**Status:** done 2026-11-22

**Read first (2026-11-21, pull requests #56 and #58).** The A* loop in `src/router_search.cpp` now has two copies of its track step: the general one, and one for default-class nets (`single && !p.has_neck && !count_dom`). A change to the step, the cost or the heuristic is made in both, and the golden hashes and `--count-cost-first` (which takes the general one) are what show a slip. The heuristic is computed in whole cells since #56.

**Why.** The heuristic is the octile distance to the target's bounding box. It knows nothing about
walls, so a search that must go round a dense part floods its window.

**Do.**
- For a connection whose window exceeds a threshold, or whose search passes an expansion count
  without reaching the goal, run a backward Dijkstra from the target set on the coarse grid with
  layers projected. Use `h = max(octile, coarse_distance - slack)`, with the slack chosen so h never
  overestimates.
- Cache the distance map per net tree while the tree is unchanged.
- Keep corridors, then measure whether they are still needed.
- The repair budget is a fraction of negotiation's expansions: fix it to absolute values or
  re-derive the fraction, and say which.
- Added 2026-11-19 (evening), from [LITERATURE.md](LITERATURE.md); each is a hypothesis:
  - **The backward pass as an exact failure test.** Build the coarse grid so that a coarse cell
    is passable when any fine cell in it is. Where the backward pass cannot reach the source, the
    fine search cannot either: return failure without it. 12 of the 20 costliest searches on
    video and coldfire fail. A test compares outcomes with the test on and off.
  - **Run the pass at the costs of the moment**, as pcb-routing's first pass does, and say
    whether that or static costs gives fewer expansions. Its notes say the pass still covers
    about a quarter of the board per connection: hence the threshold and the cache above.
  - **Measure a landmark table beside it** (distances from a few landmarks on the static grid,
    one lookup per landmark). Keep whichever takes fewer expansions in total; record both.
  - **Count the pass's work in the gated total.** The gate measures expansions; a pass the gate
    cannot see would look free. The report already carries coarse expansions.
  - `astar_weight` is 1.0 by default. With a weight above 1, keep the octile heuristic or say in
    the user guide what the new one does to the result.

**Output.** Changes. Baselines updated.

**Tests.** Admissibility on random boards with walls (h never exceeds the true cost); cache
invalidation when the tree changes.

**Done when.** Total expansions down at least 30% on coldfire and on video, no board routes fewer by
KiCad's count, 0 new DRC.

**In absolute terms (item 22, `f8c6c7b`).** coldfire expands 293,643,806 today, so at most
205,550,664; video 1,178,726,653, so at most 825,108,657. Routed today, by KiCad's count:
ecc83-pp 20/20, complex_hierarchy 112/112, pic_programmer 125/125, multichannel 160/200, StickHub
224/226, interf_u 194/200, coldfire 516/534, video 1347/1458. If item 23 lands first and lowers
the expansions with the same output, the 30% is of item 23's recorded figures, not these.

**Restated 2026-11-21, evening.** Item 23 landed. From record 0015 (the newest; expansions are
the same on any machine): coldfire expands 293,620,764, so at most 205,534,534; video
1,121,643,719, so at most 785,150,603. The item changes output, so it lands after item 35's
record (section 4). **Optional, before building** ([LITERATURE.md](LITERATURE.md), "Fifth
round"; ours, unmeasured): on a sample of searches, the share of expansions that fall outside
the band "distance from the start plus distance to the goal within 10% of the best". It bounds
what confining the search to that band could save and nothing else, and it needs two whole
Dijkstra passes per sampled search. **Done when** does not depend on it.

**Result (2026-11-22).** Met on every criterion (commit `624332c`, merged with `main` `fb846e3`,
record `pc/0002`, KiCad 10.0.8, Clang 23.1.6 `-O3 -ffp-contract=off`, Lee's PC in use):
- **Total expansions (including all backward heuristic expansions)** fell **34.45% on coldfire**
  (`293,620,764 -> 192,474,031`, target `<= 205,534,534`) and **36.25% on video**
  (`1,121,643,719 -> 715,031,871`, target `<= 785,150,603`). Across all 8 demos expansions fell
  **34.45%** (`1,499,283,944 -> 982,727,155`), with every board lower.
- **No board routes fewer by KiCad's count, and 0 new DRC on all 8 demos:** total KiCad routed
  rose from `2698/2875` to **`2702/2875`** (`+4` on `interf_u`, `194 -> 198/200`; all other 7
  demos unchanged). Both rule-corpus gate boards stay complete with 0 DRC and 0 class-width issues
  (`pic_programmer-rules` `5,057,603` exp, `-8.6%`; `complex_hierarchy-rules` `1,443,483` exp,
  `-19.4%`). `coldfire --escape-planner` gains `+2` by KiCad (`530 -> 532/534`, router
  `539 -> 541/542`, `0` new DRC, `287,853,392` exp).
- **PC wall time** (3-round interleaved A/B via `tools/ab_bench.py`, `main` `fb846e3` vs
  `624332c`, Clang 23.1.6, PC in use; `bench/sweeps/2026-11-22_item-9-heuristic-ab/`): sum of
  medians **253.68 s -> 202.79 s (1.25x, -50.89 s)**; `video` **1.31x** (`186.49 -> 141.98 s`),
  `coldfire` **1.15x** (`55.44 -> 48.18 s`), `complex_hierarchy` **1.10x** (`0.28 -> 0.26 s`);
  `interf_u` 0.90x (`7.60 -> 8.49 s`, routing +4 more connections); `ecc83-pp`, `pic_programmer`,
  `StickHub` and `multichannel_mixer-unrouted` not resolved.
- **What was built (`src/heuristic.hpp`, `src/router_search.cpp`, `src/router_grid.cpp`):**
  1. Corridor/window-clipped octile target box (`eff_tbox`) in `search_window`: tightens the octile
     box to legal goals inside the window/corridor (excluding barred and hard-occupied goals).
  2. Post-negotiation (`hard_ || penalised()`) 2-stage admissible backward A\* on `ctx_[0]` only:
     Stage 1 (`CoarseHeuristic`, 3D per-layer `B=4` corner lattice with clipped corner coordinates
     and `L_inf` guidance, lazy square evaluation at current static/occupancy/history costs
     accelerated by `h_stat_kind_`/`h_stat_via_` and 8×8 `blk_nz_h_`, early stop at `f_src + 16`)
     activates at 8,192 expansions (or immediately on a per-tree/window cache hit); Stage 2
     (`FineBackwardHeuristic`, direction-free fine-grid backward A\* capped at 250,000 expansions)
     escalates at 131,072 (penalised) / 524,288 (hard) while keeping `max(octile, coarse, fine)`
     active with Pathmax and `kFlagExpanded` pop filtering.
  3. Exact failure test: when either backward pass exhausts the window without reaching any source,
     no fine path exists and `search_window` returns failure immediately (preserving `met_edge`).
     Exhausted maps remain cached per tree/window and answer reachability for sibling pads in
     `O(|sources|)`; non-exhausted maps require matching `source_set_hash`.
  4. `--astar-weight` above 1.0 keeps the plain octile heuristic (documented in
     `docs/USER_GUIDE.md` and `docs/ARCHITECTURE.md`).
  5. Backward expansions are counted in `coarse_expansions`, the gated total `expansions`, and
     `extra_budget_`. `allocate()` reserves 14 B/node once for `ctx_[0]` (`forbid` + coarse +
     lazy fine).
- **Decisions measured (1-run screen on `interf_u`, `coldfire`, `video` against `a5507d8`, full
  table in `bench/sweeps/2026-11-22_item-9-heuristic-ab/README.md`):**
  - *Current vs static costs:* current costs win decisively (`video` `-36.3%` vs `-5.8%`, saving
    341 M expansions).
  - *3D per-layer vs 2D projected:* 3D wins decisively (`video` `-36.3%` vs `-3.5%`, saving 367 M
    expansions; 2D projection hides single-layer copper walls on 4-layer boards).
  - *Static ALT landmark table (16 landmarks, `B=8`, cached):* `-3.1%` on `video` (201 s) because
    static landmarks cannot see dynamic routed copper or congestion; not kept.
  - *Exact failure test on vs off:* saves 297.5 M expansions on `video` (`-36.3%` vs `-9.7%`),
    31.2 M on `coldfire` (`-34.4%` vs `-23.8%`), and 10.6 M on `interf_u`, with equal or higher
    completion.
  - *Backward A\* vs backward Dijkstra:* backward A\* saves 16 s on `video` and 3.5 s on `coldfire`
    with slightly fewer total expansions.
  - *Corridors kept:* turning corridors off with the new heuristic increased expansions by +65.3%
    on `coldfire` and +72.6% on `video` (though routing +9 and +46 more connections, a useful data
    point for item 11).
  - *Repair budget (`extra_budget_`):* raised `kExtraWorkFloor` from `40,000,000` to `65,000,000`
    while keeping `kExtraWorkShare = 0.1` so boards larger than `video` still scale with board
    size. Because `eff_tbox` shrank negotiation by 18–30%, `0.1 * negotiation` dropped `video`'s
    budget from 62.5 M to 51.1 M and starved second chance/repair; the 65 M floor decouples
    post-negotiation from negotiation speed-ups on today's boards.
- **Verification:** 233/233 `ctest` pass on Clang 23.1.6 (`-Werror`) and MSVC 19.52 (`/W4 /WX`)
  with identical golden hashes; `tests/test_heuristic.cpp` verifies admissibility on random
  multi-layer walled grids (including unaligned windows, early stop, expansion cap, and
  via-from-source) and `tests/test_router.cpp` covers exact failure test on/off, cache
  invalidation on tree growth, sibling-pad reachability on exhausted cache, Stage-2 escalation,
  and `--astar-weight > 1`; `tools/determinism.py --threads 32 --project-rules` passed 8/8;
  `--count-cost-first` verified `skippable_relaxed == 0` on `interf_u` and `coldfire`;
  `tools/incremental_check.py` passed on `pic_programmer` (`0.065 s`, `0` new DRC). `BASELINES`,
  `FULL_BASELINES` and `PLANNER_BASELINES` updated in `tools/ci_regression.py` (cloud `seconds`
  preserved). Optional fifth-round band measurement was not run.

### 10. Constant-time clearance for wide and high-clearance classes

**Status:** done 2026-11-22

**Closed on the merged router (2026-11-22, pull request #66, after item 9 merged as #67). Both
bars are met there, and item 9 did part of it.** On Lee's PC, five interleaved rounds against
`main` `354b529`, 32 threads, the PC in use, every session and expansion count identical:
StickHub-rules-sealed 9.54 s to 5.41 s (1.76x), StickHub-rules 6.99 s to 4.02 s (1.74x),
interf_u-rules 12.24 s to 9.38 s (1.27x to 1.33x round by round; the tool's verdict is "not
resolved" because one round ran fast for both builds). **interf_u-rules against interf_u:
1.07x on that `main`, 0.86x with this item** (medians of the rounds' ratios), against a bar of
1.25x. Item 9's heuristic had already put it under the bar: it made interf_u slower on the PC
(it routes 4 more there) and cut the rule board's expansions to fewer than interf_u's (50.5M
against 57.2M). So the bar is met with room, and what this item added is the 1.3x on the rule
board itself. The sealed layout is 5.4 s against the 30 s bar. The 8 demos against the same
`main` (three rounds): every session identical, no board resolved either way. What follows is the record of
how the item got there, measured against `main` before item 9.

**Taken on 2026-11-22**, second of Lee's queue (34, 10, 32, 24, 14, 16), after item 34's code merged (#64).

**Result so far (pull request #66, 2026-11-22). One bar met before the item began, the other not
met. Lee, 2026-11-22, 13:01 UTC, asked whether to close it at 1.34x or continue: "please
continue". The item stays in progress.**
- **Read first, as asked:** the 2025 paper (Chang and Chang, IEEE TCAD 45(5), from Lee). Its
  frontier checking tests only the cells newly covered when a search steps from a valid cell
  (O(k(w+d)) a move against O((w+d)^2)), not at the start of a wire or at a via; 77% fewer cells
  checked on its nine boards, no timing of that step. It speeds the disk walks only, and it
  does not apply to the occupancy as this router uses it (the largest count under the disk,
  which cannot be updated from a crescent). Not built: remembering the answers removes the
  walks it would shorten.
- **The profile, before building** (the brief's "confirm with item 3's profile"). The
  hypothesis was the exact checks. On today's router (after #42, #56, #58) a sampled profile
  of interf_u-rules has the three tests of the class nets at 28% of the run and none
  dominant: the occupancy under the disk 11%, the exact check 10%, the static disk test 6%
  ([bench/profiles/2026-11-22_interf_u-rules](../bench/profiles/2026-11-22_interf_u-rules/README.md)).
- **Built: all three remembered, the routes unchanged.** The exact check per (width,
  clearance) class and grid edge, and the static disk test per disk and cell, are kept the
  first time they are asked, in the form the default class's edge cache uses; they depend on
  the board alone, so they are the same whichever search asks first (the brief's condition
  for lazy pages). The occupancy under a disk is kept per thread until a net is stamped. No
  distance transform and no count map per class radius: stamping is untouched, which was the
  brief's worry about the maps. `RouterOptions::self_check` compares every kept answer with
  the fresh one (0 differences in the tests). The tables go through item 34's allocator.
- **Measured on the PC** (32 threads, five interleaved rounds, the PC in use, sessions and
  expansions identical; the quietest run, with the answers read in the search's loop):
  StickHub-rules-sealed 8.60 s to 4.04 s (2.13x), StickHub-rules 6.81 s to 3.45 s (1.97x),
  interf_u-rules 13.72 s to 10.40 s (1.32x); StickHub and interf_u not resolved; on the 8
  demos no board slower and every session identical
  ([bench/sweeps/2026-11-22_item10-class-tests](../bench/sweeps/2026-11-22_item10-class-tests/README.md)).
- **The 30 s bar, restated as the brief asks.** It was set at 248 s on the 2-core machine.
  On the PC the sealed layout took 8.5 s before this item (#42, #56 and #58 did that), so the
  bar was met before anything here was built, on both layouts. **Proposed in its place, for
  Lee to set:** StickHub-rules-sealed under half of that 8.5 s on the PC. It is 4.04 s.
- **The 25% bar: on the line, not met.** interf_u-rules over interf_u on the PC, by the median
  of five rounds' ratios, in three runs: 1.24x, 1.26x and 1.31x (the last on a busy PC); 1.71x
  on `main`. It expands 1.11x the nodes, which no clearance test changes. What is left of the
  three tests is about 16% of the run, mostly the loads from the tables.
- **Built at Lee's request (13:31 UTC), after both had been set aside:** a near-obstacle zone
  per class (sound; it had been set aside as saving no loads) and no exact check where the
  net's padded disks are free at both ends (set aside for want of a proof; built with a gate on
  the rasterised radius, a numerical search and a self-check behind it, and still not proved:
  `docs/ARCHITECTURE.md`). Exact checks asked fall about 3x; **the PC shows no time gained**
  (the bench page's section 1d). They stay in because Lee asked for them and they cost nothing
  measurable; whoever returns to this item should not expect more from fewer exact checks.
- **What might still move the bar, as hypotheses:** the general loop of the search is slower
  per expansion than the default class's own loop (about 6% of interf_u-rules by the profile):
  a loop of its own for a class net that does not neck down. And a count map per class radius
  in place of the per-thread occupancy table, which moves cost to stamping.
- **0 new DRC:** KiCad's DRC on StickHub-rules, interf_u-rules, StickHub-rules-sealed and
  item 25's 19 stand-in boards, before and after: the same routed counts, vias and track
  length, 0 new violations (the cloud machine; the brief's "record both series before and
  after" is that page's section 3).
- **StickHub-rules joined the gate** (`tools/ci_regression.py`, and the corpus step of
  `.github/workflows/ci.yml`): 204 routed, KiCad 197/226, 13,363,826 expansions.
- **Not done from the brief:** the static distance field and the count maps per class (not
  needed for what was measured); row runs for the disk loops; a build flag for an instruction
  set; `point_in_shape`'s tolerance. Each stays as the brief describes it.

**Read first (2026-11-21, pull request #58).** Part of this item's ground is built: the four static maps are one 4-byte word per cell (`static_cell_`: owner in 28 bits, wire keepout, near, near-wide), and the exact checks use `segment_closer_than` (squared distances, falling back inside a 1e-12 band). #58 measured that on the 8 demos, not on the rule boards this item is about. Not built: anything that makes a wide or high-clearance class's disk test cheaper, which is still this item.

**Why.** Finding 4. A net in a wide or high-clearance class tests a disk of cells per move, so the
cost grows with the square of the clearance. **Hypothesis:** this, as much as the sealed-in pins, is
behind StickHub-rules taking 311 s. Confirm with item 3's profile before building.

**Do.**
- **Static side:** per layer, a distance field to the nearest foreign static copper, capped at the
  largest class radius, built once with an exact Euclidean distance transform. A disk test becomes
  one comparison; the exact check stays for the band the grid cannot decide.
- **Occupancy side:** one count map per distinct class radius. Stamps write each map at its radius;
  a lookup is one cell.
- Own pads are handled as now.
- Key the maps by (width, clearance) class, not by one clearance for every net laid in a run: that
  is pcb-routing's limit (section 5), and a single high-voltage net would make every pair keep its
  distance.
- The corpus fix this item listed moved to item 25 on 2026-11-19, and is done. **Names changed
  with it:** the board this item calls StickHub-rules, with the 250 s and 311 s figures, is now
  written by `tools/rule_corpus.py --sealed` as **StickHub-rules-sealed** (248 s, the same
  16,362,627 expansions). The default StickHub-rules is a new layout (193 s, 197/226). Item 25's
  measurements, all on synthetic boards, bear on the hypothesis above: with one HV net on a
  stripped StickHub, a 1.5 mm clearance costs 5.1 µs per expansion and 3.0 mm 11.4 µs against
  1.1 µs, with about the same expansions, which this item's maps address; a 0.8 mm POWER class
  costs 2.5x the expansions and 21 connections, which they do not. Record both series
  (`rule-corpus`, `synthetic-hv`) before and after.
- Added 2026-11-19 (evening), from [LITERATURE.md](LITERATURE.md); each is a hypothesis:
  - **Read the 2025 frontier-checking paper first** (IEEE 11115112). It is the only PCB source
    for this item and nobody has read it. If it cannot be fetched, say so and ask Lee for the PDF.
  - **Measure stamping, not only lookups.** With a count map per class, a move is one read and
    the cost moves to stamping and unstamping: a disk of cells round every cell of a path, once
    per class. Repair is 70% of StickHub-rules's time and repair rips up and re-lays. Record
    stamp and unstamp time per phase before and after.
  - **Build the static field lazily, in pages**, shared by classes whose rules are the same, if
    building it whole costs more than a small re-route (item 6 re-routes in under a second).
    A page must depend on the board alone, so that it is the same whichever search asks first.

**Output.** Identical if the disk and the field agree cell for cell; a test asserts that on random
boards and classes. If exact agreement costs too much, accept a baseline change and show it.

**Tests.** Disk against field; stamping and unstamping restore every map.

**Measured for item 22 (`f8c6c7b`, the 2-core VM).** StickHub-rules 246.9 s (16,362,627
expansions at 15.1 µs each, against StickHub's 1.1 µs; repair is 174 s of it), so under 30 s is
8.2x. interf_u-rules 76.1 s against interf_u's 25.3 s, 3.0x: no more than 25% slower is 31.6 s at
today's interf_u. Item 8 did not move StickHub-rules (250.4 s before it), and stamping is 1.8 s of
its run: the time is in the exact checks, as the hypothesis above says.

**Added 2026-11-20 (evening), at Lee's request: vectorisation, and a profile by function.** Lee
asked whether compiler auto-vectorisation could help. Read and measured on `13a9977` in the cloud
VM; the figures are in [PERFORMANCE.md](PERFORMANCE.md) ("Work outside A*") and
[bench/profiles/2026-11-20_stickhub-rules-sealed](../bench/profiles/2026-11-20_stickhub-rules-sealed/README.md).
Each point below is a hypothesis until this item measures it. (It came in pull request #40,
whose branch was named `item-10-...`: that was not a claim on this item.)
- **Where the time is.** One sampled run of the ordinary build on StickHub-rules-sealed
  (synthetic): `exact_ok` and what it calls is 86% of the processor time, the grid's disk loops
  7%. One board, one machine: sample a second board with classes (interf_u-rules, coldfire)
  before the design rests on it.
- **`hypot` is 46% of that run.** The exact checks take lengths with `norm()`
  (`include/kr/geometry.hpp`), which calls `std::hypot`: four times for each pair of segments
  that do not cross (a pair that crosses returns 0 before any length is taken). How often
  `norm()` or `hypot` ran was not counted: the 46% is the sampled run's share of processor time,
  and the nearest count is from the other, instrumented run (gprof), where `dist_point_segment`,
  which takes one length a call, was called 16,105 M times; `norm()`'s other callers are not in
  that figure. The grid router already avoids it (`len2` in
  `src/router_internal.hpp`) because C libraries may round it differently. Two ways, cheapest
  first, to try before anything larger:
  1. Compare squared distances first, and call `hypot` only when the squared distance is
     within a guard band of the threshold. Identical output by construction if the band is
     wide enough for the rounding of the squares; a test asserts it against today's function
     on random segments and shapes at the threshold.
  2. `sqrt(dx*dx + dy*dy)` in `norm()`, as `len2` does. Simpler, and the same on every
     platform while each build rounds each `double` operation once: IEEE 754 makes `*`, `+`
     and `sqrt` correctly rounded, `-ffp-contract=off` (`/clang:-ffp-contract=off` for
     clang-cl) stops fused multiply-add, and the x86-64 and ARM64 builds do not use x87's
     wider registers. A build that contracts or uses x87 could differ; the golden hashes in
     the three `build-test` jobs check this. A length may differ from `hypot`'s in the last
     bit, so a check at the threshold may flip: run the gate and the golden hashes, and treat any moved board as a
     baseline change to show.
  Either is a small change in `src/geometry.cpp` and `include/kr/geometry.hpp`, which every
  lane reads: say so in the pull request.
  **Done, 2026-11-21: the second way, as #42** (`ccb96d9`; the item itself stays open). `norm()`
  takes `sqrt` of the sum of squares and falls back to `std::hypot` only where that sum would
  overflow or vanish. Measured on the 2-core VM against `main` `593144f`
  ([bench/profiles/2026-11-20_hypot-ab](../bench/profiles/2026-11-20_hypot-ab/README.md)):
  byte-identical sessions on ten boards; StickHub-rules-sealed (synthetic) 1.38x by the medians
  of three interleaved pairs, less than the 46% suggested because the squares, divisions and
  intersection tests that feed each length are still paid; interf_u-rules (synthetic), interf_u
  and coldfire within what the VM can show; all 8 demos unchanged in routed counts and
  expansions (record 0015, and a run of the merged code kept beside the profile). **The timings
  are a screen: cloud times, with interleaved pairs on four boards only. The gain is to be
  measured on Lee's PC, on all 8 demos** (decision 24).
  - The first way (#41, closed) measured 1.52x on the `main` of the day before, against 1.44x
    for the bare `sqrt`, and is exact by construction. It was not merged: it is about 80 lines
    for about 5% more on one synthetic board. It remains an option on top of #42.
  - What review of #42 found, and what was done: a coordinate near 1e155 overflowed (the
    fallback); an exactly tangent contact computes a gap of 0 or of one rounding error
    depending on how a length rounds, so the verifier and `pull_tight` now treat a gap within
    1e-6 um (`kZeroGap`) as touching.
  - **Left open, a hypothesis for whoever takes this item:** `point_in_shape` is still an exact
    test. A grid point exactly on a pad's edge is a terminal or not depending on the last bit
    of a length (it was so with `hypot` too, differently on each C library). A tolerance there
    changes which cells are terminals: two router tests then route differently, so it is a
    routing change with baselines to move, to be tried and measured on its own.
  - `dist_point_segment`'s own dot products still overflow for coordinates near 1e155.
- **The exact checks after that.** The static field above is what removes most of them: record
  `exact_edge_checks` before and after, and how many shapes each remaining check walks. For the
  checks that remain: reject a shape by its bounding box before walking its edges
  (`dist_segment_shape` is called 4.7 times a check and a polygon costs 13.5 segment
  distances); a cache by class and edge, as `edge_blocker` keeps for the default class; polygon
  edges stored as arrays so that the minimum over edges vectorises. The last is floating point:
  it is exact only if each edge's distance is computed by the same operations in the same order
  (a minimum may be taken in any order), with no fused multiply-add. The golden hashes on all
  three platforms decide.
- **The disk loops as row runs** (the idea Lee liked; the answer that proposed it said the disk
  loops were where this board's time goes, which the profile does not bear out). Store each disk
  as runs (`dy`, first `dx`, length); take a path without bounds checks when the cell is at
  least the disk's reach from the grid's edge; each run is then a maximum over adjacent `uint16`
  counts or a comparison over adjacent `int32` owners, which the compiler vectorises and which
  is exact, being integers. **Its ceiling on this board is about 1.08x** (7% of the time), and
  the count map per class above removes the occupancy loop altogether. Worth doing only if the
  maps are not built, or for the loops they leave, and only after the exact checks are cheap
  enough for 7% to matter. Test: runs against offsets, cell for cell, on random disks; identical
  sessions.
- **Build flags.** Add an option that names an instruction set (`-march=x86-64-v3`,
  `/arch:AVX2`), off by default so that release binaries and CI stay portable. Not
  `-march=native`. Never `-ffast-math` or `/fp:fast`: they let the compiler reorder floating
  point and the sessions would differ between machines. With AVX2 on GCC and Linux `ctest`
  passed 167 of 167, golden hashes included; MSVC and Clang were not tried, and the build sets
  no contraction flag for MSVC, so the golden test on Windows is the check there.
- **Measure before keeping any of it:** on Lee's PC (it may be in use: `AGENTS.md`, "Speed is
  measured on Lee's PC"), the AVX2 build against the ordinary one on all 8 demos, and on
  StickHub-rules-sealed beside them, at least three runs each, interleaved, median and range,
  expansions and sessions equal. Under about 5% it is not worth an option.
  **A screen on the cloud VM, 2026-11-20, not a verdict:** `-march=x86-64-v3` showed no gain on
  the three boards tried (interf_u, coldfire and the synthetic StickHub-rules-sealed), with
  identical sessions
  ([bench/sweeps/2026-11-20_vm-hypot-avx2-weight](../bench/sweeps/2026-11-20_vm-hypot-avx2-weight/README.md),
  two or three interleaved rounds). Five demos were not run and nothing was run on the PC, so
  whether the flag gains anything is still open: the comparison above, on all 8 demos on the PC,
  decides.

**Done when.** StickHub-rules under 30 s and interf_u-rules no more than 25% slower than interf_u,
both with 0 new DRC; StickHub-rules joins the gate; item 25's stand-in boards are recorded before
and after. (The 30 s was set against the layout now called StickHub-rules-sealed. Working
assumption since item 25: it applies to both layouts, and the implementer says which was met.)

**Since 2026-11-21, evening.** The 30 s and the 25% were set on the 2-core cloud machine. They
are times, so they are now measured on the PC (decision 24), with item 35's harness, and the 30 s
is to be restated from the PC's figure for the board before the change: say in the pull request
what it was restated to. Item 34 goes ahead of this item in the lane (section 4): build on the
allocator it leaves. The item changes output, so it lands after item 35's record.

### 11. Congestion-aware global routing

**Status:** done 2026-12-15

**Closed 2026-12-15 (Step S13, PR #204 `c76daf1b`, [evidence](../bench/sweeps/2026-12-15_s13-global-route-8demos/README.md)):** 48-run exclusive Step M2/M3 interleaved A/B (`--pin-main-cpu 20`, ordinary pages) of opt-in `--global-route` vs default across all 8 KiCad demos on `main` `76149457` (`0` new KiCad 10.0.8 DRC on all 8 demos, `1t == 32t` deterministic): `video` resolved **`1.621×` faster** (`305.61 -> 188.49 s`, `-45.62%` exp) at `-6` routed (`1,423/1,458`), `pic_programmer` resolved `1.190×` faster (`125/125`), while `coldfire` regressed **`0.505×` slower** (`34.06 -> 67.43 s`, `-7` routed) and `interf_u` regressed **`0.439×` slower** (`4.62 -> 10.53 s`, `+1` routed) due to post-negotiation `repair` blow-up (`coldfire` `1.46 -> 27.20 s`, `interf_u` `0.79 -> 5.08 s`). **Lee's disposition (2026-12-15):** keep `--global-route` opt-in as-is, close default promotion as **NO-GO**, and close item 11.

**Decision (Lee, 2026-11-23).** Recover the connections lost with opt-in `--global-route` while retaining the expansion gains required below. PR #70 and PC record `pc/0004` measured the original trade-off. Test recovery against the item 9 reference and compare default and guided routes on current main. See the [per-net comparison and recovery screen](../bench/sweeps/2026-11-23_item11-recovery/README.md).

**Recovery screen (2026-11-23).** The congested-pad fallback left interf_u at 189/200, dropped coldfire from 516 to 507 and video from 1342 to 1337, and exceeded the video expansion ceiling. All eight default sessions matched. The rejected patch has no PC slot. The ordinary-first-pass screen also missed acceptance: interf_u recovered three against incumbent guidance but video fell to 1333 at 510,697,993 expansions. The matched seed shows 63 ordinary versus 82 guided conflicts after pass two on interf_u. The ordinary-second-pass screen ([run 45264515461](https://github.com/lfarrand/hyperroute/actions/runs/45264515461), `026205a`) passed every control and was rejected on routing. Interf_u reached 191/200 at 65,640,510 expansions, coldfire 507/534 and video 1341/1458 at 614,832,195. There were zero new DRC and the default sessions were unchanged. Pass two cut interf_u's conflicts from 86 to 67. Once guidance resumed, all three boards returned to the incumbent's conflict plateau, as with the ordinary first pass. The early-pass hypothesis is rejected and no PC slot is requested. Guided passes three onward produce both the plateau and video's expansion gain, so changing them is a separate trade-off, not a narrow recovery. Item 11 remains in progress.

**Decision (Lee, 2026-11-24, roadmap step 07).** Keep item 11 open for one [bounded selective-release trial](../bench/sweeps/2026-11-23_item11-recovery/selective-release.md). Preserve guided passes one and two; give at most one ordinary retry to a repeatedly conflicted net from pass three. Keep guidance opt-in and all existing acceptance thresholds.

**Selective-release trial (2026-11-24, recorded no-go).** [Run 45357847830](https://github.com/lfarrand/hyperroute/actions/runs/45357847830) attempt 2, head `ef12dcf`, KiCad 10.0.8, protocol unchanged. All five routing jobs succeeded. Defaults matched on all eight demos. The one-thread guided replay matched the two-thread candidate. Grants reconciled, the first two guided passes were unchanged, and every board had zero new DRC. Acceptance rejected the candidate. Raw rows are in [bench/sweeps/2026-11-23_item11-recovery](../bench/sweeps/2026-11-23_item11-recovery/README.md).

| Demo | Default / guided / candidate KiCad | Candidate expansions | Bar | Verdict |
|---|---|---:|---|---|
| ecc83-pp | 20 / 20 / 20 of 20 | 51,968 | — | pass |
| interf_u | 198 / 189 / 192 of 200 | 69,176,686 | 198 within 57,178,706 | fail: 6 short, 11,997,980 over |
| pic_programmer | 125 / 125 / 125 of 125 | 4,116,745 | 125 within 5,311,093 | pass |
| StickHub | 224 / 224 / 224 of 226 | 6,632,984 | 224 within 6,632,984 | pass |
| multichannel_mixer-unrouted | 160 / 160 / 160 of 160 | 3,673,084 | — | pass |
| complex_hierarchy | 112 / 112 / 112 of 112 | 1,928,999 | — | pass |
| kit-dev-coldfire-xilinx_5213 | 517 / 516 / 516 of 534 | 172,297,457 | at least default 517 | fail: 1 below default |
| video | 1347 / 1342 / 1342 of 1458 | 423,804,600 | 1347 within 429,019,122 | fail: 5 short |

Video's session is the guided reference: 15 grants, none kept, 983,040 expansions charged. Interf_u used 16 grants, kept 4, and charged 820,976, then finished at 192/200. Guidance stays opt-in. The 29-board qualification and PC timing are not run for this candidate. Item 11 stays in progress.

**Result (2026-11-22, opt-in `--global-route`, pull request #70, PC record `pc/0004`; raw data in
[bench/sweeps/2026-11-22_item11-global-routing](../bench/sweeps/2026-11-22_item11-global-routing/README.md)).**
Built as a standalone, deterministic PathFinder-style negotiated global router (`src/global_router.hpp`,
`src/global_router.cpp`), parameterized by boundary capacities, via capacities and cell size with
`GlobalGraph::coarsen()` and `GlobalRouter::lower_cells()` ready for item 31's multi-level stacking.
The report records `work.global_nodes`, `work.global_expansions` and `work.global_seconds`, and folds
coarse expansions into `coarse_expansions` and the gated total `expansions`. Default routing
(`--no-global-route`) is byte-identical on all 8 demos.

**Measured on Lee's PC** (AMD Ryzen 9 9950X3D2, 32 threads, Clang 23.1.6 `-O3 -ffp-contract=off`,
KiCad 10.0.8, `--large-pages`, PC in use, against `main` `a29d38c` / `pc/0003`):
- **All 8 demos, 0 new KiCad DRC violations, 32t/1t byte-identical determinism verified:**
  - `video`: `422,821,560` vs `715,031,871` exp (**-40.9%**, negotiation `-57.1%`), 3-round interleaved
    median **109.35 s** `[108.14..111.59]` vs **149.09 s** `[142.61..155.97]` (**1.36x faster**),
    `135,648` coarse nodes, `0.51 s` coarse stage, `1342/1458` routed (`-5` vs `1347/1458`).
  - `kit-dev-coldfire-xilinx_5213`: `171,604,169` vs `192,474,031` exp (**-10.8%**, neg `-27.3%`),
    48.38 s vs 47.95 s (0.99x, not resolved), `56,784` coarse nodes, `0.09 s`, `515/534` (`-1`).
  - `pic_programmer`: `3,208,813` vs `5,311,093` exp (**-39.6%**), **0.78 s** vs **1.09 s** (**1.39x
    faster**), `125/125` routed (same 9 vias), `35,490` coarse nodes, `0.03 s`.
  - `multichannel_mixer-unrouted`: `3,844,417` vs `5,026,043` exp (**-23.5%**), **0.87 s** vs **0.99 s**
    (**1.14x faster**), `160/200` routed, `24,864` coarse nodes, `0.01 s`.
  - `complex_hierarchy`: `1,363,103` vs `1,020,459` exp (`+33.6%`, post-neg), 0.39 s vs 0.27 s (0.70x),
    `112/112` routed, `18,190` coarse nodes, `0.01 s`.
  - `interf_u`: `62,259,943` vs `57,178,706` exp (`+8.9%`; neg `-62.6%`, post-neg `+52.8%`), 9.56 s vs
    8.71 s (0.91x, not resolved), `189/200` routed (`-9` vs `198/200`), `28,290` coarse nodes, `0.03 s`.
  - `ecc83-pp` (`56k/L`) and `StickHub` (`133k/L`): below the 250k cell/layer threshold, skipped
    identically (`20/20` and `224/226`, 0% exp delta, not resolved).
  - **All 8 combined:** `671.8M` vs `982.7M` exp (**-31.6%**), sum of medians `171.41 s` vs `210.12 s`
    (**1.23x**, `-38.71 s`), `2687/2875` vs `2702/2875` routed (`-15`), 0 new DRC on all 8.
- **What was not reached and why it stays opt-in (`--global-route`):** across 8 architectural variants
  (`v1`–`v8` in the sweep README), no setting satisfied all **Done when** clauses simultaneously:
  1. On `video`, after item 9 cut expansions from `1,179M` to `715M` (`511M` negotiation + `204M`
     post-negotiation), cutting total expansions by `>= 40%` (`<= 429M`) requires cutting negotiation by
     `>= 57%`. Strict-hotspot adaptive corridors (`v4b`, merged) reach `-57.1%` negotiation / `-40.9%`
     total (`422.8M`, `1.36x` faster), at `-5` routed connections; wider corridors restore and beat
     completion (`v4`: `1350/1458`, `732M`; `v7`: `1355/1458`, `805M`; `v1`: `1357/1458`, `1,324M`, and
     `coldfire` `524/534`) at higher expansion cost.
  2. On 2-layer `interf_u`, all 8 variants routed `189–195/200` (`-3` to `-9` vs `198/200`), because
     1 mm coarse capacities cannot model 2-layer pin-to-pin topological traps (142 tight 254–264 µm
     channels).
  3. Soft layer bias (`1.25x`) degraded `octile_h` tightness on 4-layer SMD boards (`+35%` exp/pass),
     hard 3D layer locking stalled conflict convergence, periodic replans every 3 passes spiked
     conflicts, and a corridor corner-graph geodesic heuristic saved only 4% on pass 1 while slowing
     later passes. Single replan after pass 3 with adaptive `R=0/R=1` 2D corridors and 90° inner-corner
     smoothing was the clean Pareto winner.
- **What board size `--global-route` is for (AGENTS.md):** large multi-layer boards (`>= 4M` cells/layer,
  4+ layers, 250+ mm, 500–2000+ nets), where `video` already gains 1.36x / `-41%` expansions at `< 0.5%`
  coarse overhead (`0.51 s`). Item 31's tiled large-board corpus (2x–16x `video`) will measure how
  global-corridor savings, completion and `global_nodes` / `global_seconds` scale above today's demos.

**Why.** Negotiation on video never converges: it ends with about 215 nets in conflict and the
endgame does the rest. Corridors are chosen without regard to congestion.

**Do.**
- A coarse graph from the existing coarse cells per layer. Each boundary gets a capacity: the tracks
  that fit through its statically free cells at the default pitch. Vias get a per-cell capacity.
- Route every connection on the coarse graph with negotiated congestion over capacities.
- Detailed search runs inside the assigned corridor widened by two coarse cells, and falls back to
  the full window on failure.
- Every few detailed passes, re-plan the nets still in conflict with real occupancy as demand.
- Layer assignment from the coarse route biases; it does not forbid.
- Small boards skip the stage.
- Added 2026-11-21 (item 31): build the coarse stage so that it can be applied to its own output.
  It takes a graph with a capacity on each boundary and a cell size as a parameter, and does not
  assume that the level below it is the fine grid; the corridor it hands down is a set of the
  lower level's cells, whatever that level is. Record per board, in the report, the number of
  nodes in the coarse graph and the coarse stage's time. Do not build a third level here.
- Added 2026-11-19 (evening): no floating-point field solve chooses corridors. A resistor or
  harmonic field gives no lower bound and puts byte-identical output at risk (LITERATURE.md,
  "Physical analogies"); negotiated routing on the coarse graph is the form to build. Count the
  coarse stage's work in the gated total, as in item 9.

**Output.** Changes. Keep it behind `--global-route` until the numbers hold on all boards.

**Tests.** Capacity calculation; a coarse route respects capacity where a solution exists; fallback
when the corridor fails.

**Done when.** video's expansions down at least 40% against item 9's result with at least as many
routed; interf_u, StickHub and pic_programmer route no fewer and take no more expansions; 0 new DRC.

**Fixed reference.** Item 9 PC record `pc/0002` at `624332c` supplies the denominator. Video must route at least 1347/1458 with at most 429,019,122 expansions (60% of 715,031,871, rounded down). Interf_u must reach 198/200 within 57,178,706 expansions, StickHub 224/226 within 6,632,984, and pic_programmer 125/125 within 5,311,093. These are KiCad counts. Compare the router counts and current-main results separately.

### 12. Snapshot batches: negotiation that scales with cores

**Status:** done 2026-12-15

**Closeout (2026-12-15, Step S9 — #187 `7d131e35`, #191 `f296b042`, #193 `fe54818a`, #196 `2b50986d`).**
Exclusive-PC pinned (`--pin-main-cpu 20`, ordinary pages) `--wide-batch` scaling on `video`
([Step S9/S10/MC1 evidence](../bench/sweeps/2026-12-14_s9-s10-mc1-wide-batch-scaling/README.md))
measured `3.43×` negotiation at default `--max-scratch-mb 2048` (`4` workers, short) and **`5.01×`**
at `8` real workers (`83.66 -> 16.69 s`, **MET `>= 5.0×`**; **`5.86×`** at `16` workers) with
**`-36.57%` expansions** vs sequential default (`742.3M` vs `1,170.2M`, **MET**) and exact
`1t == 4t == 8t == 16t == 32t` determinism. Subsequent landings resolved both remaining caveats:
Step S7 (#191, [evidence](../bench/sweeps/2026-12-14_s7-wide-batch-drc-floors/README.md)) cut `video`
routed deficit from `-19` to **`-9`** (`1,420/1,458` at `-26.53%` expansions, `0` new DRC on 29/29
boards), and hybrid Step MC3 (#193 / #196, [evidence](../bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md))
unlocked `16` workers inside default `2 GiB` (`video` negotiation `5.54×` at `16t`, `4.43×` at `8t`
post-S7; whole-board `4.40×` / `64.43 s` vs `283.39 s` default). Item 12 is closed with its measured
figures; the remaining `-9` routed trade on `video` (signed 9-board list) is handed to Lee in Step S8
(item 64).

**Conflict-colouring screen (#99, 2026-11-25).** All five candidates lost connections on StickHub and interf_u. None qualified for PC timing. Lee chose to remove this prototype and retain the [screen results, scripts and source revision](../bench/sweeps/2026-11-23_item12-conflict-coloring-design/README.md). Item 12 remains open.

**Disjoint padded-corridor upper-bound experiment (2026-11-24, roadmap step 06; `--profile-corridors`,
`src/corridor_profile.hpp`, [bench/sweeps/2026-11-24_item12-corridors](../bench/sweeps/2026-11-24_item12-corridors/README.md)):
whole-domain candidate stopped.** The stop rule applies when each search reserves its whole recorded, clearance-padded 2D domain for all its expansions. With eight workers the ceilings are 4.19x on coldfire and 4.89x on video. Reserving only padded expanded cells gives 4.77x and 5.63x. On video the unordered LPT simulation gives 4.74x for expanded cells. The 5.63x ceiling leaves 5x open with another schedule. The fixed-order DAG figures also describe one list schedule. Determinism alone does not require the original commit order. See the sweep for all eight boards. Item 12 remains in progress. Timing is to be measured on the PC.

**Its experiment was run on 2026-11-22 with item 27 (pull request #63); Lee then parked the item** (08:40 UTC: "start the queue first"), and asked for it to be worked on again at 18:15 UTC the same day (below). Item 27's measurement gives its ceiling: replayed from one sequential run, groups of 32 nets routed side by side whatever their windows give at most 5.17x on video's negotiation at 8 workers and 3.82x in groups of 8 (`bench/sweeps/2026-11-22_item27-pool-step1/`), if routing nets without sight of each other costs no extra pass. This item's bar is 5x.

**Taken up again on 2026-11-22 (Lee, 18:15 UTC; pull request #75,
`bench/sweeps/2026-11-22_item12-first-pass-at-once/`). The 5x bar is still out of reach, and
nothing built here changes that: the item stays `in progress` for Lee to close as a recorded
negative or to restate.** What was done instead of forcing it:

- **Built, the one part of "route a pass against a frozen snapshot" that is exact:**
  `--first-pass-at-once` (off by default). In the first pass sharing costs nothing, so no net's
  search reads another's route. The pass's nets are routed in one run of item 27's pool, each as
  its batch would have routed it, and stamped in batch order. On the ten boards of
  `/tmp/cmp/dsn` (the 8 demos' exports and two with synthetic rules) every session, expansion
  count and routed count is `main`'s (`a29d38c`) at 1 and 2 threads, and so is every phase's
  count in the report but diagnostics no route reads (`search_table_drops` on video, 4 against
  3; counts of cache misses that can differ by one or two at more than one thread).
  **After the review of the pull request (`8fdec3e`):** the search table's counts and the
  repeats are the ordinary pass's as well (the identities are made after the run, batch by
  batch; video's drops are 3 and 3; a board with a net of a later batch routed again alone is
  now in the tests, where the repeats used to differ); a run stopped inside the pass counts
  only the nets it started; and the batch size no longer caps the workers with the option.
  **On Lee's PC (2026-11-22, build `96f711b`, three interleaved rounds, 32 threads):** neither
  `--max-scratch-mb 16384` (video 4 workers to 32, coldfire 9 to 32) nor `--first-pass-at-once`
  on top of it gives a resolved difference on any of the 8 demos (video 165.68, 163.60 and
  160.59 s; coldfire 56.56, 54.86 and 54.18 s). video's processor time is about its wall time,
  so the worker count is not what limits the run.
- **What it can give, in expansions (a ceiling, not a time):** the first pass is 3.9% of
  video's negotiation and 5.4% of coldfire's, so at most 1.04x and 1.05x on negotiation there
  for any number of workers. It is 55% of negotiation on `interf_u-rules` (synthetic rules),
  where one net is half the pass: 1.38x on negotiation at two workers or more. Small demos:
  1.03x to 1.32x of the whole run. **Not measured on the PC.**
- **Found: on a large board `--threads` has not been setting the worker count.** Each worker's
  search state covers the whole grid and `max_scratch_mb` (2048, with no option) caps the
  workers: video gets 4 and coldfire 9 at `--threads 32` (measured). The thread sweeps of video so far
  cannot have had more than a few workers (4 on today's `main`). The branch adds `--max-scratch-mb` and the report's `workers`.
  This bears on item 13 and on decision 19's "8 threads" as much as on this item.
- **Not built, and why:** the exact keep-if-unchanged schedule for the later passes (its
  ceiling, replayed in the experiment below, is 1.03x to 1.23x); the bus-like synthetic board
  (every schedule already fails the stop rule on the boards the item names).
- **To decide (Lee):** close the item as a recorded negative with the option kept or dropped
  after its PC measurement, or restate the bar. The cores' share then rests on item 13.

**The experiment (2026-11-22; `bench/sweeps/2026-11-22_item12-snapshot-experiment/`): a no-go
against this item's bar.** `--snapshot-batch`, `--snapshot-halve-every` and `--snapshot-apart`
(off by default) take a pass's nets several at a time whatever their windows. In expansions and
the router's own routed counts, with no KiCad check:

- **No schedule is inside the stop rule on video, coldfire and interf_u together**, and none
  that keeps the routing could give more than about 1.4x on negotiation with workers to spare.
  This item's bar is 5x.
- A fixed group size loses connections (groups of 8: video 21 fewer, coldfire 11 fewer). A
  size that halves keeps the routing on video and interf_u but is sequential after a few
  passes (1.25x to 1.43x possible). Keeping contending nets apart converges like today's
  batches and routes 1.7 to 2.6 nets a group (1.15x to 1.38x possible).
- The exact schedule (keep a result only if nothing it read changed) was estimated, not built:
  at its best 1.23x on interf_u, 1.08x on coldfire, 1.03x on pic_programmer.
- **Found on the way:** today's batching costs expansions on coldfire (one net at a time routes
  it with 0.66x the expansions for one connection fewer), and keeping contending nets apart
  routes coldfire with 3 more connections for 0.80x the expansions and interf_u the same for
  0.55x to 0.86x, while it is worse on StickHub and mixed on video. Neither is this item's aim;
  both are candidates for Lee to place.
- Not run: the bus-like synthetic board, and KiCad's DRC. **The item is parked, open, for Lee to close as a
  recorded negative or to redirect.**

**Why.** A batch may hold only nets with disjoint windows, and a big net's window covers the board,
so much of each pass is serial. During sharing passes overlap is harmless: two nets on one cell
conflict, and negotiation exists to resolve that.

**Do.**
- **First an experiment, with a stop rule** (point 4 of the 2026-11-19 reassessment). Behind a
  hidden option, on video, coldfire and a bus-like synthetic board: record conflicts left after
  each pass, total expansions and routed count for the sequential run and for each batch schedule
  tried. Stop and write up a no-go if no schedule ends within 10% of the sequential run's
  expansions with no fewer routed; the item is then complete as a recorded negative and item 13
  proceeds on its own. pcb-routing's two failed attempts are in LITERATURE.md; do not repeat them
  unchanged.
- In sharing passes, route a batch against a frozen snapshot of the maps and stamp results back in
  net order, without disjoint windows and without clipping. The result depends on batch composition,
  not on the thread count.
- Bound staleness: batch size shrinks with the pass number and where nets share a congested region.
  Record every schedule tried.
- No-sharing phases keep disjoint windows.
- Check `max_scratch_mb` at 16 or more threads on video's grid.
- Added 2026-11-19 (evening), from [LITERATURE.md](LITERATURE.md); each is a hypothesis:
  - **Schedules to try first** (SPRoute 2.0): results buffered and applied when the whole batch
    has finished; nets that share a congested region put in different batches; the batch size
    falling with the pass number by a fixed rule; small nets kept out of the first pass. The
    batch size must never depend on the thread count.
  - **The bus-like board is the hard case**: it is where pcb-routing's two attempts failed.
  - The two convergence candidates that stood here moved to item 28 on 2026-11-20: they change
    how many passes a board needs, not how a pass uses the cores, and are judged on other boards.
- Added 2026-11-20:
  - **Use item 27's pool.** No thread is created in this item; a batch is a set of tasks.
  - **Record conflicts after each pass in the report** (`phases` rows have no such field today;
    the count is only in the log line). Item 28 reads the same field.
  - **One more schedule to try, exact where the others are not. A hypothesis, ours and from no
    source read:** route a net ahead of its turn against the maps as they stand, and when its
    turn comes keep the result only if nothing it read has changed since (item 23's change
    stamp over the coarse cells it expanded, if item 23 has landed; otherwise a stamp of this
    item's own). A result that fails the test is thrown away and the net is routed in its turn.
    What is kept is what the sequential run would have routed, so the session is the sequential
    run's for any thread count, and idle workers always have something to take. Count how often
    the test fails per pass: the wasted work is the cost.
  - The experiment is judged in expansions on the VM. The 8-thread figure of **Done when** needs
    the PC: if it cannot be measured, build on a go and record the figure as not yet measured.

**Output.** Changes.

**Tests.** Identical sessions for 1 and N threads; a batch of overlapping nets ends conflict-free.

**Done when.** Negotiation on video at least 5x faster at 8 threads than at 1 (decision 2 for the
machine), total expansions within 10% of the sequential run, routed counts not lower, determinism
green.

**In absolute terms (item 22, `f8c6c7b`).**
- Negotiation on video is 624,915,128 expansions in 18 passes, for any thread count.
  On the 2-core VM it takes 327.5 s at 1 thread and 329.7 s at 2, so 5x of the VM's 1-thread
  figure is 65.5 s; the VM cannot run 8 threads.
  On Lee's PC, measured 2026-11-20 (one run each, the PC in use): 260.4 s at 1 thread and
  198.6 s at 8, so 5x of the 1-thread figure is 52.1 s.
- The sequential run's total on video is 1,178,726,653 expansions, so within 10% is at most
  1,296,599,318; on coldfire 293,643,806, so at most 323,008,186. If item 9 or 11 lands first,
  the sequential run is theirs.
- The experiment's stop rule uses the same totals. Routed today: video 1347/1458, coldfire
  516/534.
- Today 24% of video's negotiation expansions run in batches of two or more nets (coldfire 5%).

### 13. Endgame, second chance, repair and clean-up in parallel

**Status:** done 2026-12-15

**Closeout (2026-12-15, Step S10 — closed short of `3.0×`; #187 `7d131e35`, #190 `59d8b892`, #194 `842c6d68`).**
In Step S10 (#187, [evidence](../bench/sweeps/2026-12-14_s9-s10-mc1-wide-batch-scaling/README.md)),
`8t` vs `1t` late phases fell short of `3.0×` on both boards (`1.66×` `coldfire` / `2.43×` `video`
pre-C6; `1.29×` / `1.69×` full) because Step C6's `layer-change reroute` ran serially (`39%–41%` of
`8t` time). Step MC2 (#190, `RepairOverlay` parallel `layer-change reroute`) then scaled LCR to
**`2.56×`** at `8t` on both boards, and re-scoring Step S10 in #194
([evidence](../bench/sweeps/2026-12-14_mc2-s7-mc3-m2-qualification/README.md)) raised full late phases
at `8t` vs `1t` to **`2.11×`** on `video` (`84.11 -> 39.87 s`; pre-C6 `1.95×`) and **`2.54×`** on
`coldfire` (`11.61 -> 4.57 s`; pre-C6 `2.80×`). Both boards remain short of `3.0×` due to serial
`endgame` (`14.52 s` on `video`) and narrow late-pass tails. Per `AGENTS.md`, what is proven is merged
(`--speculate N`, Step S6 parallel repair, Step MC2 parallel LCR) and item 13 is closed short with its
exact figures; solo single-net A* speedup moves to item 77 (`MC5`).

**Un-parked by Lee on 2026-11-22, 18:15 UTC** (with items 12, 28, 29 and 15, in parallel where possible). It had been parked that morning with nothing built.

**Built on 2026-11-22: the second chance and repair, with the same routes** (`src/router_speculate.cpp`,
`--speculate N`; [ARCHITECTURE.md](ARCHITECTURE.md), "Units run ahead on replicas"). **The [29-board PC qualification](../bench/sweeps/2026-11-24_item13-late-phases/README.md)
measured the threefold target on 2026-11-24. Both target boards missed it. The feature stays opt-in.**

- **Which phase first.** On today's `main` (`a29d38c`, item 9's heuristic in), counted on the
  cloud machine in expansions: coldfire spends 27.7 M in the second chance, 33.0 M in repair,
  8.0 M in the second chance after clean-up, 9.4 M in clean-up and 7.6 M in the endgame (of
  192.5 M); interf_u 10.9 M, 17.3 M, 0.9 M, 4.0 M and 2.3 M (of 57.2 M). video: 93.8 M in the second
  chance, 51.5 M in clean-up, 59.0 M in the endgame and nothing in repair or the second chance
  after clean-up, the budget being spent (of 715.0 M). The two second
  chances and repair are four fifths of what follows negotiation on coldfire, so they came first. **On video only
  the second chance has units: its endgame and clean-up, 110 M of the 204 M after negotiation,
  are untouched by what is built, and so is every phase the Done when counts there.**
- **Not the batching this item describes, and why.** Most of that work is whole-board searches
  with sharing priced (64 detour searches hold 19.6 M of coldfire's second chance), which no
  disjoint box contains. What these two phases do have is attempts that mostly change nothing:
  a pass that gains nothing puts the net back, a repair that does not pay is undone bit for
  bit. So the attempts that follow the one under way are run ahead, each on a replica of the
  router with maps of its own, and the routing thread takes their `route_net_from` answers in
  order while it does every stamp, check and budget test itself. A unit that changes the board
  cancels the units started ahead of it.
- **Output: unchanged**, which is more than the item asked ("may change"). On the cloud
  machine, against `main` at one thread: the sessions of ecc83-pp, complex_hierarchy,
  pic_programmer, multichannel_mixer, StickHub, interf_u, interf_u-rules, coldfire and video are
  byte-identical (file-name lines apart) at the default width with 2 threads, and all but video
  at width 3 or 4 too (video with more than one replica did not fit the machine's memory); expansions, searches and each phase's repeats are equal. The budget cut-off therefore
  lands on the same net. Tests: `tests/test_speculate.cpp`, also under the thread sanitizer.
- **What can be said without a clock.** Of the expansions of each phase, the part that came
  from units run ahead (the routing thread did not search for them): coldfire second chance
  24.9 M of 27.7 M, repair 13.6 M of 33.0 M, second chance after clean-up 7.7 M of 8.0 M; video
  second chance 79.5 M of 93.8 M;
  interf_u 8.4 M of 10.9 M, 5.2 M of 17.3 M, 0.5 M of 0.9 M. Repair gets less because the
  first unit after every repair that pays, and the first of every round, is run by the routing
  thread (beside the units ahead, so that share is not a ceiling). On interf_u five repairs
  pay, and at width 4 the crew wasted 13.4 M expansions against the phase's 17.3 M: **repair
  on interf_u may gain nothing, or lose, and only the PC can say.**
- **Memory.** A replica is a whole router: about one more one-thread run each (coldfire 730 MB
  alone, 1,638 MB with one replica, 2,341 MB with two; video 1,416 MB alone). By default at most 7 replicas and at
  most 8 GB of them by estimate. Sharing the static maps is the fix and is not built: it is
  also the condition for the run-ahead being on by default ("What would let it be on by
  default", below).
- **Measured on Lee's PC, 2026-11-22 to 23 (three interleaved rounds, `c3523d7` against `main`
  `54edc04`, sessions identical in all five variants): the 3x is not met.** The five phases
  after negotiation together are 1.27x faster at 8 threads than at 1 on coldfire (21.54 s to
  17.02 s), 1.20x on video (42.29 s to 35.26 s) and 1.33x on interf_u. The second chance alone
  is 1.88x, 1.46x and 1.91x faster; repair 1.11x on coldfire and 1.27x on interf_u (no loss);
  the endgame and clean-up, not built, do not move and are 20.4 s of video's remaining 35.3 s.
  The whole run at 8 threads is 39.66 s against `main`'s 44.02 s on coldfire and 126.20 s
  against 132.56 s on video. One thread and `--speculate 1` cost nothing that shows. **Peak
  private memory, measured 2026-11-23 at 8 threads:** video 6,465 MB by default against
  `main`'s 2,727 MB (11,940 MB with `--speculate 8`), coldfire 6,878 MB against 1,835 MB; with
  the run-ahead off, `main`'s exactly. In those single runs video was not faster than `main`
  (160.3 s against 154.5 s, not interleaved), so video's 1.05x wants measuring again.
  **Measured again, five interleaved rounds against `main` with #82 (`a89feea`), the PC in
  use:** not resolved on any board by the tool's test; round by round the run-ahead was faster
  in four of five on video (4% to 6%) and coldfire (7% to 14%), slower in one (4% and 7%), and
  faster in all five on interf_u. Likely real and small on video; not proved.
- **Opt-in since 2026-11-23, at Lee's word ("Please make the run-ahead opt-in before merging
  #73").** `--speculate` is 1, off, unless given; `--speculate 0` asks for what was the default
  (the thread count, at most 8, within 8 GB of replicas by estimate), and `--speculate N` for N.
  The figures on this page headed "by default" were measured when it was on by default: read
  them as `--speculate 0`. Figures:
  `bench/sweeps/2026-11-23_item13-pc-threads/README.md`.
- **What would let it be on by default: sharing the static maps** (added 2026-11-23 at Lee's
  word; a condition stated, nothing measured or built).
  - **Why it is off.** Its memory, against what it gains: at 8 threads video peaks at 6,465 MB
    against `main`'s 2,727 MB and coldfire at 6,878 MB against 1,835 MB, for a gain on the
    whole run that the five interleaved rounds did not resolve on any board (faster in four
    rounds of five on video, by 4% to 6%, and on coldfire, by 7% to 14%: above).
  - **The condition.** A replica is built from the same board and options, so its grid, static
    maps and terminals are the router's own, held a second time. Sharing them between the
    router and its replicas is what is expected to remove most of a replica's memory, and so
    what would let the default be asked of Lee again. The default stays his decision.
  - **Not measured: how much of a replica the static maps are.** A replica also keeps maps
    that cannot be shared (its own occupancy and conflict counts, history, repair records and
    search state). "Most" is an expectation until a replica's bytes are counted array by array
    on coldfire and video (the report lists the router's own large arrays under
    `large_pages.arrays`; a replica has the same grid).
  - **To do, in this order.** Count the bytes. If the static part is the larger, share it: the
    maps filled when the grid is built are read only, but the caches filled as the run goes
    would be written by the router's threads and the crew's at once. Their answers depend on
    the board alone, so sharing changes no route; the writes must be as safe between routers
    as they are between one router's threads. Then measure on the PC, on all 8 demos, at 8 threads with `--speculate 0`: peak
    private memory beside `main`'s, and the run's time in interleaved rounds.
  - **Tests.** Sessions and expansions identical to `main`'s for any `--threads` and
    `--speculate`, as today; the speculation tests under the thread sanitizer with the caches
    shared; a replica built and dropped leaves the router's maps as they were.
  - **Why it might fail.** The static maps may be the smaller part of a replica, and then the
    memory stays. Lower memory does not make the gain larger: with the endgame and clean-up
    not built, the whole run's gain may stay unresolved, and the default would still not be
    earned. The bar (how much more memory than `main` is acceptable by default, and for what
    gain) is not set: it is Lee's to give.
- **What was to be measured (kept for the record; done, above).** The 3x of the **Done when** is a time on the PC at 8 threads
  against 1, on all 8 demos. To run there: this branch at `--threads 1` and `--threads 8`
  (three interleaved rounds, `tools/ab_bench.py --require-identical`), the per-phase seconds of
  second chance, repair and cleanup second chance from each report, and `main` at 8 threads
  beside it; then `--speculate 1` against the default at 8 threads to show the mechanism's own
  part, and `--threads 1` against `main` at 1 thread to show the two tests added to the search
  loop cost nothing.
- **Residual phases, 2026-11-23.** The recovered three-round PC reports give the original
  three-phase sum (endgame + repair + clean-up) at one and eight threads: 14.024 s and
  12.995 s on coldfire, 20.632 s and 20.377 s on video (medians at `c3523d7`). Even a
  zero-cost endgame alone would leave 11.787 s and 10.835 s at eight threads. The
  [profile and measurement handoff](../bench/profiles/2026-11-23_item13-residual/README.md)
  records work sizes, discarded expansions and scratch. The bounded candidate is a
  whole-net fallback beside the seeded attempt on the same net. Its value depends on
  how often the seed rejects and how much work then overlaps. `--profile-endgame` now
  records each serial choice and the time from seed launch to fallback launch. The linked
  handoff gives one 29-board PC launch with `--profile-residual` for endgame, clean-up
  decisions and rollback, and the existing crew’s page-array peaks, cancellations and
  final wait. The [2026-11-24 PC capture](../bench/profiles/2026-11-24_item13-residual-pc/README.md)
  completed all 174 runs. Across 29 boards each round yielded 12 fallback pairs and 344
  modeled stale clean-up snapshots among 762 adjacent eligible pairs. Even with free replay,
  the two candidates together could save at most 7.6–8.2% of the measured three-phase time on
  coldfire and 13.2–16.5% on video under whole-board invalidation. Step 22 does not advance
  these candidates for the threefold target. Other item 13 parallelism remains open.
- **Step 23, 2026-11-24.** At `1962cab5`, three rotated one/eight-thread pairs on every
  board preserved the sessions and logical work. For endgame + repair + clean-up the ratios
  of median times were 1.264× on coldfire (16.454 s to 13.022 s) and 0.867× on video
  (27.182 s to 31.367 s). Including both second chances gives 1.242× and 0.956×.
  At eight requested threads coldfire reported eight workers/seven replicas and video
  four workers/three replicas. The [PC record](../bench/sweeps/2026-11-24_item13-late-phases/README.md)
  gives each board’s ranges, scratch and process memory. Roadmap step 26 (item 16) can
  use this completed measurement dependency; its via, connectivity and time gates still
  require its own tests.
- **Left of the item.** The endgame and clean-up (17 M of coldfire's 86 M after negotiation),
  which need the batching by disjoint boxes; sharing the static maps between replicas; the
  search inside one connection (the MultiQueue hypothesis), not started; the wait at the end
  of a run for a crew thread still building its replica (next).
- **A crew thread still building its replica at the end of a run is waited for** (added
  2026-11-23 at Lee's word; read in the code at `ef20375`, not measured, nothing built).
  - **What happens.** A crew thread builds its replica (`make_replica`, then `spec_prepare`,
    in `SpecCrew::run`) without asking whether the run is over. The end of a phase does not
    wait for it (`spec_finish`). The end of the run does: `spec_report` waits until every crew
    thread is idle, which a thread that is building is not, and `~SpecCrew` joins it. The
    replica is then freed unused.
  - **What it costs.** At most the time one replica takes to build (the crew's threads build
    side by side), once in a run, and only with `--speculate` asked for. A crew starts once
    the units have cost 2 million expansions, so it is met when the later phases end soon
    after that. The recovered PC reports give the summed replica build seconds, but do not
    time the part of shutdown spent waiting. See the [residual-phase profile](../bench/profiles/2026-11-23_item13-residual/README.md)
    for all eight demos before #82 and five more rounds on three of them after #82.
  - **Measured 2026-11-24.** The wait under the crew mutex was zero in 87 traced runs
    across all 29 boards, including the 13 boards that started a crew. Keep the final-wait
    counter for larger boards. If a material wait shows, let a build be given up when
    the run is over (the build asks between its stages), and have the report count only the
    replicas that were finished.
  - **Tests.** A run made to end while a replica is being built (a `speculate_break` value
    that holds the build until the run's end is reached, no clock) returns without the build
    finishing, with the session of a run that starts nothing ahead; the thread sanitizer job.
  - **Why it may not be worth it, or fail.** Where the later phases are long the replicas are
    built long before the end, so the wait may be nothing on the boards that use the
    run-ahead. With the wait gone, how many replicas the report counts depends on timing
    (routes do not). Sharing the static maps would make a build short and take most of this
    with it: if that is done first, measure again before building this.

Earlier note from the morning of 2026-11-22: Item 27's measurement says what it is worth: 44% of video's expansions, 48% of coldfire's and 71% of interf_u's are in these phases, so item 12 at its ceiling gives under 2x on a whole run without this item.

**Read first (2026-11-21, pull request #58).** The endgame, the second chance and clean-up no longer count every net's conflicts at each attempt: they keep `net_conflicts_` and each net's box (`net_box_`), and test only the nets whose boxes overlap. Batching these phases must keep both right for every net a batch touches. `RouterOptions::self_check` recounts everything and says what differed: run the item's tests with it on.

**Why.** These phases run on one thread and are a large share of coldfire's time.

**Changed 2026-11-20.** Decision 16 is reversed: this item is no longer the eleventh. It depends
on item 27 (the pool) and item 23, not on item 12 (decision 22). Its tasks go through item 27's
pool, so a worker that finishes its net takes another's. It shares `src/router_repair.cpp` with
item 14: whichever lands second adapts to the first. Half of video's time and 56% of coldfire's
are in these phases (item 22), so no gain in negotiation alone can give more than about 2x.

**Do.**
- **Endgame and second chance:** take the next nets in the fixed order whose touch boxes are
  disjoint, rip them up, route them concurrently without sharing and clipped to their boxes, stamp
  back and run the clash check in order. A net that fails inside its box is redone alone.
- **Repair:** evaluate chains for nets in disjoint regions concurrently, each with its own undo log,
  committed in net order. A chain that leaves its region aborts and reruns sequentially.
- **Budget:** charge expansions in commit order, so the outcome matches a sequential run with the
  same batching.
- **Clean-up:** the same batching over nets with vias.
- Added 2026-11-19 (evening), a hypothesis: 18 of the 20 costliest searches are whole-board
  searches that batching cannot help. Parallel search inside one connection (the MultiQueue
  router in [LITERATURE.md](LITERATURE.md)) is deterministic only with a heuristic that does
  not overestimate and a stop rule that waits until no queued node can beat the best path.
  Measure it on those searches before building the batching for them.

**Output.** May change. Deterministic for any thread count.

**Tests.** Identical sessions for 1 and N threads; the budget cut-off lands on the same net either
way; the thread sanitizer job.

**Done when.** Endgame plus repair plus clean-up at least 3x faster at 8 threads on coldfire and
video, routed counts not lower, determinism green. Then check the phase C target (video 300 s,
coldfire 100 s on the 2-core VM) and record the result either way.

**Since 2026-11-21, evening.** The 3x is measured on the PC with item 35's harness, at 8 threads
against 1, on all 8 demos with each board's figures given (decision 24); coldfire and video are
the boards the bar is on. The phase C target was set on the 2-core cloud machine and is checked
against whatever item 35's last step restates it to; until Lee restates it, record the PC's
figures beside it and say that the target is open. **Read first** (restored: it was on the
project's status page and not here): [LITERATURE.md](LITERATURE.md), "Fourth round", for the
Moctar paper and fastroute's `stream_parallel`, before choosing how a single search is split.

**In absolute terms (item 22, `f8c6c7b`, the 2-core VM; these phases run on one thread, so the
thread count does not enter).**

| board | endgame (s) | repair (s) | clean-up (s) | the three | a third of that | second chance (s) | all four | a third |
|---|---|---|---|---|---|---|---|---|
| coldfire | 10.1 | 11.0 | 33.1 | 54.3 | 18.1 | 87.2 | 141.4 | 47.1 |
| video | 135.0 | 0.0 | 49.0 | 183.9 | 61.3 | 149.1 | 333.0 | 111.0 |

The **Done when** names three phases and the title four: second chance is the largest of them on
both boards, so the table gives both sums, and the item should say which it met. In expansions,
the three are 58,043,534 on coldfire and 350,153,755 on video; second chance adds 83,355,134 and
203,657,770. The same phases on Lee's PC, measured 2026-11-20 (one run each, the PC in use;
these phases have no threads, so the two columns differ only by the spread between runs):
coldfire's endgame, repair and clean-up 23.0 s in the 1-thread run and 26.4 s in the 8-thread
run, second chance 34.2 s and 38.4 s; video's 90.9 s and 79.5 s, second chance 67.7 s and
58.7 s. A third of the three is then about 8 s on coldfire and 27 s to 30 s on video. Phase
C's target against today: video 665 s (target 300 s, 2.2x), coldfire 251 s (target 100 s, 2.5x);
record 0012 has the same routing at 627 s and 221 s. Routed today: coldfire 516/534, video
1347/1458.

### Phase D: completion and quality

### 14. Region rip-up and re-negotiation

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#239` `90aaee99`, Steps `C4`/`C5`):** Witnessed-neighbourhood legal-approach and bounded multi-tree regional repair landed in `src/router_repair.cpp` with exclusive-slot PC records [pc/0026](../bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json) (`2,803/2,835`, `5/8` complete, `1,461` vias, `1,301.8M` exp, `111.99 s` router) and [krt-boards/0019](../bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json) (`3,932/4,688`, `10/21` complete, `1,711` vias, `3,799.4M` exp, `251.61 s` router) at **`0/29` new KiCad `10.0.9` DRC**. Remaining `StickHub` (`222/226`) and `interf_u` (`198/200`) `B.Cu` `GND` co-negotiation follow-ups are tracked in item 94 (and bounded deterministic CDCL/UNSAT-core repair in item 82 Track B `#229`), and final demo-gap closeout sits in item 41.

**Decision (Lee, 2026-12-15 — Step C4 closed):** Lee approved funding a third bounded regional-repair candidate (moving Step `C4` -> `C5`, alongside bounded deterministic CP-SAT / UNSAT-core conflict-zone repair in item 82 Track B). Target bars stay `interf_u 200/200` and `StickHub 226/226` with `0` new DRC.

**Added 2026-11-29** ([LITERATURE.md, "TraceMaker, read as a source"](LITERATURE.md#tracemaker-read-as-a-source-2026-11-29)). Bar the copper of every net the region keeps fixed, and of every net already moved, inside the search itself, so that no expansion is spent on a path that is undone because it crosses one. Keep connections with no path on the bare board out of the region. Report beside the routed count how many open pins a kept region walls in.

The [step 24 hosted screens](../bench/sweeps/2026-11-23_item14-region-screen/step24.md)
compare bounded regional trials on the four filed open edges against the unchanged step 18 budget.

**Measured 2026-11-29 ([bench/sweeps/2026-11-29_repair-bar-locked](../bench/sweeps/2026-11-29_repair-bar-locked/README.md)).** Repair undoes moves whose new copper crosses a locked net on interf_u (5), StickHub (1), coldfire (5) and fb_t2q_* (10 to 13); the report's notes now count them. Barring the locked nets' copper during that search (`--repair-bar-locked`, off) routes 6,227 of the 29 boards' connections against 6,229, with no new DRC in either arm: interf_u −1, coldfire −2, fb_t2q_human +1. Not for repair at depth 1 as it is; the same bars may still serve this item's fixed outside nets.

**Read first (2026-11-21, pull request #58).** `touches()` rejects by `net_box_`, which only `stamp_net(net, +1)` rewrites, and repair leaves `net_conflicts_` alone on the ground that it keeps a change only when no net is in conflict. A region rip-up that keeps a state with conflicts in it breaks that ground: recount there, and run the item's tests with `RouterOptions::self_check` on.

**Revised 2026-11-22 (section 1, "the completeness gaps").** interf_u has two connections left
since item 9, not six, and StickHub two. This item now waits for item 39 and no longer for item
24: the causes it was to take from the study are known for both boards.
- interf_u: /MA10 at U9-C9 (81 conflicting cells on its best path: /OE- 42, GND 26, /MA0 13) and
  /DONE at U9-L11 (7 cells: /SEL_LPT 5, /PC-A2 2). Each routes alone on the empty board.
- StickHub: +1V8 at U1-28 and C13-1, both behind one route of +3.3V (6 cells) at the corner of
  the QFP where pins 25 and 28 are +1V8 and pin 26, between them, is +3.3V, with the capacitors
  C4, C5 and C13 beside them. The designer's board routes that corner with tracks and no
  violation: +3.3V from pin 26 straight out to C5, +1V8 from pin 28 straight out to C13, and
  +1V8 from pin 25 to C4 and on round the outside of C5 to C13 at 0.15 mm.
- **Routing the failing nets first and fixing them does not work** (measured): interf_u 192/200,
  StickHub 222/226 with +3.3V's pad 26 and C5 boxed in. The nets have to be negotiated
  together inside the region, which is what this item builds.
- Add to **Tests** a synthetic copy of StickHub's corner (two nets alternating on three pins of
  a 0.5 mm row, each with a capacitor outside).
- The bar below stands. If StickHub stops at 225/226, record which connection is left and
  compare it with pcb-routing's (item 24).

**Why.** The six connections left on interf_u each need several nets around the PGA moved at once
(26 to 55 conflicting vertices on their best paths). Freerouting and fastroute both route 200/200
cleanly, so a legal solution exists.

**Do.**
- For each incomplete net after repair: take the region its least-conflicting path crosses, rip up
  every unlocked net with copper inside it, and re-negotiate only that region with the failing net
  first, sharing allowed, fresh local history, everything outside fixed. Nets crossing the boundary
  keep their outside copper as fixed tree (item 6's machinery).
- Finish the region with the normal endgame. Keep the result only if the board routes more in total
  and is conflict-free; otherwise restore through the undo log.
- Grow the region and retry a bounded number of times, budgeted in expansions.
- Record what `--explain-unrouted` says about each remaining miss.
- Added 2026-11-19 (evening). This item no longer waits for item 13: whichever lands second
  adapts to the first. Start from item 24's causes. Try the cheaper mechanisms first, each
  with a fixed order and a budget in expansions, each a hypothesis:
  - take out the net standing in the most contested ground, and so on, then try each once with
    the rest fixed (pcb-routing's rule on a stall);
  - replan a subset of the conflicting nets chosen by a fixed rule, and repeat (the
    large-neighbourhood search of LITERATURE.md's second round);
  - re-negotiate the region in several fixed net orders and keep the best by a fixed ranking:
    complete first, then fewest missing, then least length plus vias. The attempts share
    nothing, so they may run on separate threads with the same result;
  - a solver over candidate paths only if all three fall short, bounded in nets and effort.
- Added 2026-11-23 (item 24, `bench/sweeps/2026-11-23_item24-differential-study/`):
  - Both remaining `interf_u` misses (`/DONE`, `/MA10`) are 100% legal on our `158.75 µm` grid and
    margin (`T1` 2/2 inside both `pcb-routing`'s and `fastroute`'s boards, 0 existing violations).
    Ripping up just `/DONE` + its 2 explain blockers (`/SEL_LPT`, `/PC-A2`) already routes `/DONE`
    cleanly (`199/200`, 0 DRC, `1.89M` exp). `/MA10` does **not** clear under a single default-order
    rip-up (even with 12 nets) because `/OE-`, `/MA0`, and `/CS1-` reclaim `top_copper` where both
    reference routers flip them to `bottom_copper`: prioritise **multiple fixed net orders** (and
    layer-flipping / growing the region to include `/OE-`, `/MA0`, `/WR-`, `/CS1-`, `GND`).
  - On `StickHub`, all three routers leave different nets (`HyperRoute`: `+1V8`; `pcb-routing`:
    `/U1D+`, clean; `fastroute`: `/U5D-`, 109 `track_width`), so every connection is cleanly
    routable individually. `pcb-routing`'s `+1V8` passes our `71.4286 µm` grid at the QFP corner
    (`5/7` in `T1`, with both missed corner links routed), while single-order `E` rip-up regressed
    to `223/226` — confirming multi-order negotiation is needed here too. Also watch our `+10 µm`
    pad margin if StickHub stops at 225/226 (`pcb-routing`'s `+1V8` had 4 pad hits at
    `0.1537–0.1593 mm` vs `0.1600 mm` at `+10 µm`).

**Tests.** A synthetic board that needs two nets moved at once; restore leaves the board
byte-identical when the attempt fails.

**Done when.** interf_u 200/200 and StickHub 226/226 with default settings, 0 new DRC, no more than
20% extra expansions on those boards. If a board stops short, record which connections and why.

### 15. Escape planner by default; video to full completion

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#255` `664f6df4`, Step `C9`):** Promoted `--escape-planner` to default on `main` (with KiCad `10.0.9` 1 nm RoundRect QFP fix `eb6850dd`) and recorded [pc/0024](../bench/history/pc/0024_2026-12-16_step-c9-promote-escape-planner-to-default-on-windows_eb6850d.json) (**`2,803/2,835`**, **`5/8` demos complete** including **`coldfire 534/534`**, `video 1,432/1,458`, `1,461` vias, `1,300.8M` exp, `117.07 s` router) and [krt-boards/0017](../bench/history/krt-boards/0017_2026-12-16_step-c9-promote-escape-planner-to-default-on-krt-boards_eb6850d.json) (`3,892/4,688`, `1,696` vias, `226.46 s` router) with **`0/29` new KiCad `10.0.9` DRC**. Remaining `video` (`26` open) and demo-floor accounting sits in item 41 (`C10`/`C11`).

**Step C8 (#192 `9476c0f0`) and Step C9 M2 A/B (#196 `2b50986d`, 2026-12-15): 3 of 4 Step C9 bars pass — ready for Lee's decision.**
Selective 4-sided hollow QFP filtering, `gap <= w_def_` screening, and dead-end 1-layer escape via
omission in `src/router_escape.cpp` ([Step C8 evidence](../bench/sweeps/2026-12-14_c8-fine-pitch-pad-access/README.md))
cleared three of the four Step C9 promotion bars:
1. `coldfire`: **`534/534`** (`354` vias, `-19` vs C7, `PLANNER_BASELINES` PASS) — **PASS**.
2. 8-demo vias: **`1,452`** vs `1,309` in `pc/0018` (**`+10.92% <= +15%`**, `-339` vs C7) — **PASS**.
3. Clean DRC & zero timeouts: **`0` new KiCad 10.0.8 DRC** across all 8 demos and all 5 key KRT boards (`watchy` `0` DRC, `haasoscope_pro_max_test` completes at `318/544`) — **PASS**.
4. `video` speed (exclusive Step M2 interleaved A/B in #196, [evidence](../bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md)): **`1.189×`** (`283.70 -> 337.26 s`, `+18.88%`, `1,408.4M` vs `1,170.2M` exp, down from `2.60×` in C7) in exchange for **`+6` routed connections on `video`** (`1,435/1,458`, `-320` vias / `-57.41%` exp vs C7) and **`+9` across all 8 demos** (`2,807/2,835`) — **FAIL** strict `<= 1.00×`.
**Decision (Lee, 2026-12-15 — Step C9 approved):** Lee approved promoting `--escape-planner` to default (accepting `1.189×` on `video` for `+9` clean demo connections); Step `C9` moves to `open` implementation and lands as its own output-changing PR after `S8` / `S12`. Item 15 stays `in progress` until Step `C9` and remaining `video` completion land.

**Why.** The planner routes 15 more on coldfire and 19 more on video, but adds vias (coldfire 273 to
406) and doubles video's time. Video is the largest gap left: 96 to 115 connections.

**Revised 2026-11-22 (section 1, "the completeness gaps").** Fine-pitch pads are 109 of the
129 connections open on coldfire and video (16 and 93), so this item is where most of the gap
closes. It now waits for items 14, 29, 37 and 40, and no longer for items 11 and 24.
- **coldfire with the planner today (`a29d38c`): 532/534, 0 new DRC,** 416 vias against 297
  (40% more; decision 4 allows 15%) and 287.9M routing expansions against 192.5M (49.6% more;
  288.4M against 199.9M counting `--explain-unrouted`'s searches after routing, which these
  runs had). 175 of 183 fine-pitch pins get an escape and 156 are used. The two
  left are the reader's net (item 37) and /DDAT2 at U102-83, stopped only by the reverse
  conflict count (item 40). So coldfire's bar of 534/534 is the planner plus those two items,
  and what this item has to do there is the vias.
- **video with the planner today: 1365/1458, 0 new DRC,** 18 more than without; 1044 vias
  against 707 (48% more) and 1,433.8M routing expansions against 715.0M (100.5% more; 1,592M
  against 806M counting `--explain-unrouted`'s searches after routing). 572 of 695 fine-pitch pins get an escape and 456 are used. Open then,
  93 pads: 59 stopped only by the reverse conflict count (item 40), 28 by copper, 6 with a
  clear path (item 39); by part U11 37, U24 21, U23 10, U22 9. Open by part at default
  settings: U24 29 pads, U22 27, U11 17, U23 15, U10 13. Item 29 measures all 8 and files the
  record; these two boards are a count, not that record.
- Item 11's `--global-route` is merged as an option and routes fewer (video 5, coldfire 1,
  interf_u 9 fewer). "Tell the global router about escapes" below therefore waits until item
  11 routes no fewer than the default; it is not a condition of this item any more.
- The **Video** pull request's loop (explain, group, fix the largest group) is now items 39 and
  40 for the first two groups, and item 41 for what is left after this item.

**PC update (2026-11-23).** At `9557422` the planner routed 2737/2835 demo connections against 2703/2835 by default, with zero new DRC violations. Vias rose from 1192 to 1648 (+38.3%). On KRT it routed 2901/4688 against 2916/4688. OrangeCrab exceeded its DRC ceiling (4 versus 0), as did ulx3s (26 versus 20). On video the median wall time rose from 186.12 to 399.39 s. The planner stays opt-in. [29-board PC evidence](../bench/sweeps/2026-11-23_item29-pc/README.md).

**Historical figures (item 29, 2026-11-22, `main` `a29d38c`; counts from a cloud machine; seconds
from the PC at `54edc04`).** The planner routes 16 more on coldfire (516 to 532 of 534) and 18
more on video (1347 to 1365 of 1458), with 0 new DRC on all 8 and 2736/2875 in total. It adds
vias (coldfire 297 to 416, video 707 to 1044; 1192 to 1648 on the 8 demos, +38.3% against
decision 4's +15%) and expansions (coldfire 1.50x, video 2.01x). Since item 9 the planner no
longer saves work on coldfire. Against this item's bar: 0 new DRC is met; coldfire is 2 short
of 534; the vias are 278 over the limit; video takes 1.86x the time on the PC (286.16 s
against 153.89 s) for double the expansions, so "not slower" is not met. So the planner is not ready to be the default, and the work below stands. Video is 93
short with the planner and 111 without. Two leads from the measurement: on video the share of
searches that find a path inside their corridor falls from 95.0% to 82.2% with the planner
(coldfire: unchanged), and vias touched on one layer only are at most about 12 of coldfire's
extra 119 and 75 of video's extra 337, so removing unneeded escape vias cannot reach the via
limit by itself. A screen with item 11's `--global-route` added to the planner (one run,
coldfire and video) loses the planner's gain: 516/534 and 1308/1458, 0 new DRC; the global
router as merged does not know about the escapes. [bench/sweeps/2026-11-22_item29-planner-retest](../bench/sweeps/2026-11-22_item29-planner-retest/README.md)

**Do, in two pull requests.** Start from item 29's figures for today's `main` (added 2026-11-20):
the via and time figures in **Why** are record 0007's, from before items 1, 6 and 8.
- **Planner:** tell the global router about escapes (reserve coarse capacity outward from each
  escape via); find why video doubles (**hypothesis:** the extra fixed copper lengthens searches
  near the parts); remove unneeded escape vias in clean-up; use a smaller via class for escapes
  where the board's rules allow one; plan parts with fewer pins if that gets StickHub's QFN its
  last two connections.
- **Video:** no new mechanism is planned on purpose. Run `--explain-unrouted` on what is left,
  group the misses by cause, fix the largest group, repeat. Candidates: neck-down that tapers,
  via-in-pad where footprint and rules allow, plane fan-out for pads cut off from their pour.
- Added 2026-11-23 (item 24, `bench/sweeps/2026-11-23_item24-differential-study/`):
  - On `coldfire`, `pcb-routing --coarse-first --max-states 60000000` routes **all 16 fine-pitch
    QFP misses cleanly (`527/534`, 0 DRC) using only `146` vias total** (`43` signal escape vias vs
    our `48`, and `71` signal mid-route vias vs our `167`): 14 of 16 missed nets use `<= 1` via
    onto a single inner layer (`In1.Cu`/`In2.Cu`/`B.Cu`), and `/IRQ-7` (`R124-1`–`U102-95`) stays
    on `Top_layer` with `0` vias in both reference routers. Skip pre-planning escape vias for pads
    that can connect directly on the component's own layer, and combine selective escape planning
    with item 16's mid-route via reduction (the baseline's 167 mid-route signal vias are why
    `--escape-planner` hits 416 vias against decision 4's `+15%` limit).
  - On `video`, auditing `fastroute`'s `1458/1458` routes against `video`'s `0.2000 mm` minimum
    track width proves **40 of our 111 misses (`36%`: 32 fine-pitch, 5 no-blocker, 3 congestion)**
    rely on illegal `< 0.20 mm` neck-down (`0.15–0.10 mm`) and do not count as legal references;
    **71 of 111 (`64%`: 62 fine-pitch, 5 no-blocker, 4 congestion)** have legal `>= 0.20 mm` paths
    in `fastroute` (where `fastroute` uses `279` vs our `87` `signal | escape` vias and `107` fewer
    `signal | mid_route` vias). Target those 62 legal-width fine-pitch escapes first; treat the 32
    sub-0.20 mm fine-pitch pads as the prime test for item 41's legality bar.

**Tests.** Per fix, a synthetic board that reproduces the group's cause.

**Done when.** Planner on by default with coldfire 534/534, video not slower than with it off, vias
within the limit of decision 4, 0 new DRC on all 8; otherwise it stays opt-in with the reasons
recorded. Then video 1458/1458 inside the phase C time target. The total is then 2835/2875; the 40
left are multichannel's parts outside the outline.

### 16. Post-route optimisation

**Status:** done 2026-12-14

**Why.** Freerouting uses 48 vias on interf_u against our 59. Vias and track length are what a
designer sees first.

**Do.**
- Via minimisation beyond the per-net reroute: try removing each via pair by rerouting between its
  neighbours on one layer, in a fixed order, keeping only strict improvements.
- If the single-layer attempt fails, test Waffle v2's second attempt. Reroute just that
  connection with a higher via cost and a fixed expansion allowance.
  Compare both attempts against the original copper. Give the vias saved and added millimetres
  per accepted change. Respect the permitted length detour, locks and declared pair constraints.
  A control with the second attempt disabled measures its contribution.
- Pull-tight across junctions, and a pass that slides parallel segments apart where there is room.
- A quality table in the history records: vias, track length, segments, acute angles.
- Added 2026-12-13 (Lee): the table's audit columns, each counted on the final copper of a
  board. They report and gate nothing: a count is what a clean-up pass is judged by. Today a
  record holds `vias`, `tracks` and `track_mm` only (`tools/bench_history.py`),
  `tools/compare_routes.py` adds segments per net, and nothing reports a corner count.
  - **Right-angle corners**: two tracks of one net joined on one layer with a 90° change of
    direction.
  - **Acute corners**: the same with a 135° change of direction, which leaves 45° between the
    two tracks. These are the "acute angles" of the line above.
  - **Stubs**: track ends that touch no pad, via or other copper of their net (the loose ends
    `--drop-dangling` walks back from).
  - **Vias in surface-mount pads**: vias whose hole lies inside a single-layer pad of their net.
  - **Width changes**: joints where two tracks of one net differ in width. Those inside a pad's
    neck-down zone (`--neckdown-um`) are counted apart from the rest.
  - **Close-run length**: millimetres of track that lie at the required clearance from another
    net's track while there is room on the other side to move away. It measures the pass that
    slides parallel segments apart. The implementer fixes the test for "room" and records it
    with the first table.

  The columns are the routing rules R1 and R4 to R7 of a review checklist written for people
  ([pcb-skills](https://github.com/dennishuang85/pcb-skills), commit `30f84d5`, read
  2026-12-13). It measures nothing, and none of its thresholds is taken. The hygiene report of
  [KRT_PARITY.md](KRT_PARITY.md) ("Checking, clean-up and reports") asks for the stub count too.
- Never lose a connection, never add a violation. Budget in expansions.
- Added 2026-11-23 (item 24, `bench/sweeps/2026-11-23_item24-differential-study/`): across all
  compared demos, **over 60% of HyperRoute's excess vias are mid-route signal layer bounces and
  through-hole-only (`th_only`) vias — not SMD escapes**:
  - `interf_u` (`77` vs `45` `fastroute`): `signal | mid_route` is equal (`35` vs `36`), while
    **`signal | th_only` is `42` vs `9`** (33 of the 32-via gap; e.g. `VCC` 7 vs 1, `/MA2` 4 vs 0,
    `/MA15`/`/MD0`/`/PROG-` 3 vs 0). Prioritise single-layer rerouting and layer-switching at
    existing through-hole pads on `th_only` nets to clear the `<= 48` bar.
  - `coldfire` (`297` vs `146` `pcb-routing`, `+151`): **`signal | mid_route` is `167` vs `71`
    (`+96`, 63.6%)**, `plane` (`GND` 41 vs 16, `+3.3V` 40 vs 16) is **`81` vs `32` (`+49`,
    32.5%)**, and `signal | escape` is nearly equal (`48` vs `43`, `3.3%`). Same pattern on `video`
    (`signal | mid_route` `462` vs `355` `fastroute`, `plane` `157` vs `95`), `multichannel_mixer`
    (`signal | mid_route` `16` vs `4` `pcb-routing`), and `pic_programmer` (`th_only` `8` vs `0`).
  - Target in priority order: (1) single-layer reroute / via-pair removal on `th_only` and
    multi-via signal trunks (2–6 vias -> 0–1 via), accepting modest detour length (HyperRoute's
    tracks are currently 19–20% shorter than `pcb-routing`/`fastroute` on `coldfire` and
    `pic_programmer`); (2) same-layer daisy-chaining of nearby pads on stripped-pour power nets
    (`GND`, `+3.3V`, `+5V`), which saves ~30–50 vias on `coldfire` and `video` without losing pads.

**Tests.** Each pass on a synthetic board with a known best result; `copper_connected()` after each.
Each audit column on a synthetic board with a known count of each kind.

**Done when.** interf_u at or under 48 vias; total vias on the 8 demos down at least 10%; nothing
lost; 0 new DRC; time up by no more than 5%.

**Reviewed 2026-12-13, still open.** On Lee's PC (Windows 11 Pro, Ryzen 9 9950X3D2, KiCad 10.0.8,
`--large-pages`, against `main` `1a2f272`, commit `5cb6797`), the split `"via pair removal"` and
`"layer-change reroute"` passes with per-connection replacement, 3-way junction guard, capped
B=4 weighted A* (`1.5×`, 4,000-expansion search cap) and deterministic 3.5% work budget
(`pc/0014`, `krt-boards/0007`) cut vias across the eight KiCad demos from 1,190 to 1,049
(`-11.8%`, meeting the ≥10% bar) with routed counts unchanged at 2,704/2,835, zero new DRC
violations, and expansions up `+0.00%` to `+3.47%` (every demo and rule-corpus board inside the
5% regression gate, including `complex_hierarchy` `+3.47%` and `multichannel_mixer` `+3.43%`).
On the 21 KRT corpus boards (`krt-boards/0007`), routed counts match `main` on every board
(`3,525/4,688`), new DRC is zero on all 21 boards, and vias drop from 1,387 to 1,269 (`-8.5%`).
`interf_u` falls from 77 to 72 vias against the 48-via bar, so the item stays open; pull-tight
across junctions, parallel segment spacing, same-layer power daisy-chaining and further
`interf_u` via reduction remain for follow-up work.

**Closed 2026-12-14 (Step C6, PR #157, merged at `73110c89`).** Against `main` at `b63bff81` (`pc/0015`,
`krt-boards/0008`; KiCad 10.0.8 DRC, non-timing sweep under concurrent worker load — exclusive-slot
`pc/` and `krt-boards/` records to be filed at merge; evidence in
`bench/sweeps/2026-12-14_c6-via-rise-item16/README.md`):
- **Root cause of the `#112` via rise (`1,049 -> 1,407`, `+358` vias):** pre-cleanup (`--no-cleanup`)
  vias already rose `+408` (`1,299 -> 1,707`). Net-by-net, `+219` vias (`61.2%`) came from `+106`
  newly routed connections on gaining nets (`video` `+194`, `coldfire` `+25`), `+158` (`44.1%`) from
  unchanged nets weaving across layers under tighter exact-copper checks and longer negotiation, and
  `−19` (`−5.3%`) from `−18` lost connections. `#113`'s two passes still ran on 7/8 demos, except
  `multichannel_mixer-unrouted` where `via pair removal` burned `106,634` expansions (`82.5%` B=4
  coarse builds) and starved `layer-change reroute` (`0` exp).
- **Shipped improvements:** temporary `hist_` clear/restore (`HistGuard`), 45% `via pair removal`
  cap with span-scaled local window, O(N) vertex-use lookups, tiered `reroute_layer_changes` (fast
  zero-coarse sweep, same-layer power daisy-chaining on `>= 8`-pad nets most-vias-first,
  dirty-tracked multi-net push-aside swaps, deep/disjoint fallback), `foreign_pour_mask` guard
  preserving `StickHub --keep-pours` (`0` lost GND pad pairs after refill), 4-stage `pull_tight`
  (degree-2 splice merge, straighten, degree-3 T-junction pull-tight, parallel segment spacing), and
  the `#144` report-only `CopperAudit` columns in `--report` JSON and `tools/bench_history.py`
  (`quality_table()`).
- **29-board counts:** across the 8 demos, vias drop `1,407 -> 1,273` (`−134`, `−9.52%`; `interf_u`
  `88 -> 66`, `−25.0%`; `coldfire` `287 -> 251`, `−12.5%`; `video` `935 -> 866`, `−7.4%`;
  `pic_programmer` `5 -> 1`, `−80.0%`; 7 non-`video` demos `472 -> 407`, `−13.8%`), routed counts
  hold at `2,792/2,835`, new DRC is `0` on all 8, and expansions are `+0.00%` to `+3.16%` (`+0.71%`
  total, passing both `ci_regression.py` default and `--baselines full`). Across the 21 KRT boards,
  vias drop `1,464 -> 1,333` (`−131`, `−8.95%`), routed counts hold at `3,643/4,688`, and new DRC is
  `0` on all 21. Combined: `−265` vias (`2,871 -> 2,606`, `−9.23%`), `0` lost connections, `0` new
  DRC on 29/29 boards.
  - **Merged exclusive-slot PC records (`pc/0018`, `krt-boards/0011`, on top of `main` `652045bc` post-K2 #168 / post-C3 #164, ordinary pages, Step M2 protocol):** 8 demos hold `2,798/2,835` routed (0 lost), drop vias `1,423 -> 1,309` (`−114`, `−8.01%`; `interf_u 88 -> 66`, `coldfire 287 -> 251`, `video 951 -> 902`, `pic_programmer 5 -> 1`), `+0.706%` expansions (`+0.00%` to `+3.16%`), `324.09 s` router time, `0` new DRC; 21 KRT boards route `3,849/4,688` (20/21 exact match to `krt-boards/0010`; `haasoscope_pro_max_test` router-routed unchanged at `316/544`, KiCad `319 -> 318` from 1 fewer incidental through-via graze of an unrouted `GND` pad when `GND` drops `65 -> 46` vias), drop vias `1,734 -> 1,575` (`−159`, `−9.17%`), `+0.375%` expansions, `506.54 s` router time, `0` new DRC. Combined 29-board reduction: **`−273` vias (`3,157 -> 2,884`, `−8.65%`)**, `0` new DRC on 29/29 boards.
- **What remains open and why (closed with accepted scope notes):** `interf_u` (`66` vs `<= 48`) and 8-demo total (`1,309` on `2,798` routed vs the pre-`#113` `<= 1,071` bar on `2,704` routed). Even `--via-cost 15/25/40` during negotiation only reaches `73–84`
  vias on `interf_u`, where remaining vias sit in 3+-net crossing cliques needing global topological
  or planar layer assignment before detailed routing; and `#112`'s `+88` extra routed connections
  (including `+77` on `video`) added `+219` vias on newly closed nets alone, making the pre-`#113`
  raw total (`2,704` routed) an unequal denominator against `2,798` routed. Item 16 is closed with
  all proven post-route improvements merged (`−273` vias across 29 boards, 4-stage `pull_tight`,
  `#144` `CopperAudit` columns, `0` new DRC on 29/29 boards); parallelizing `layer-change reroute`
  under `--wide-batch` is tracked separately in item 74 (`MC2`).

### 17. Pours and power nets

**Status:** in progress

**Progress (2026-12-16):** `W1` settled in [POWER_CURRENT.md](POWER_CURRENT.md#settled-contract-lee-2026-12-15--closes-step-w1); `W2` merged in PR `#208` (`a7a70aef`, IPC-2152 per-layer copper-weight ampacity estimator & calibration in `src/current_sizing.cpp`); and `W3` merged across PRs `#210` (`c1a0c8af`), `#225` (`ab1284d6`), and `#240` (`c72a115f`) (automatic power planes, split planes, IPC-2152 copper-weight sizing, multi-via taps, stitching/return vias, `--obstacle-zones`, post-refill thermal auditor, and production hardening). Only `W5` (post-refill power copper verification on Lee's private boards) remains, waiting on item 5 (`W4`).

**Prioritized into Wave 1 & Step `W1` closed (Lee, 2026-12-15):** Lee prioritized **Automatic Power Planes (`17`, `65` [zone slice], `68`)** into Wave 1 and locked the v1 contract in [POWER_CURRENT.md](POWER_CURRENT.md#settled-contract-lee-2026-12-15--closes-step-w1) (opt-in `--auto-planes` + `--plane NET:LAYER`, whole-board + multi-net split inner planes + local pours, geometric/rail selection + IPC-2152 at `10 °C` rise using native `KiCadStackup::copper_layers[i].thickness_um` with flagged `1 oz`/`0.5 oz` fallback, native `(zone ...)` thermal reliefs / solid-connect, off-layer stubs + power vias, and automated KiCad `10.0.8` refill + DRC). Steps `W2`, `W3`, and `W6` are now unblocked; qualification on Lee's private boards (`W4`/`W5`) follows when those boards arrive. Clean-room plane-fanout additions audited on 2026-12-15: `metalrouter`'s hierarchical 3-level shared plane-via clustering (`--plane-share R`, respecting per-pad IPC-2152 ampacity so high-current pads keep dedicated vias) and `fastroute`'s direct plane targeting, rippable plane vias, fixed zone-stitching via equivalence, and `--obstacle-zones=NET_OR_CLASS` fill-polygon keepouts.

The [connection-current design draft](POWER_CURRENT.md) describes the input to the planner,
width and pour candidates, and the evidence needed after refill. Its worked example supplies
synthetic currents. Decision 38 and item 44 cover the production source. Implementation and
qualification on Lee's boards remain open.

**Why.** Lee's boards carry high current. Scope is set by item 5's findings; this is the expected
minimum.

**Lee's requirement of 2026-11-21: current decides the copper, before routing.** His words,
restated; nothing below is built or measured.
- Before it attempts to route, the router takes into account the current (amps) each connection
  has to carry.
- Higher current generally means wider traces or power planes.
- The router tries to use power planes (copper pours) where it judges they are needed.
- A pour connects several points to the same copper, so it reduces the number of traces needed.
- A pour may also suit lower-current connections, because one pour covers several connections.

What that asks of the item (our reading, not Lee's words): current is an input to planning, ahead
of the search. It sets a connection's width, or sends its net to a pour, before any path is looked
for. The choice of a pour is not only "the current is high": it is also "one pour would replace
enough traces", which depends on how many pads the net has and where they are. A net given a pour
leaves the trace problem, or shrinks to stubs and vias into the pour, so the choice changes the
connection count and the congestion the rest of the board sees. Wider traces meet item 10's cost
(a wide class adds expansions and loses connections on the synthetic boards).

**Current source.** Decision 38 settles the intended production source. Item 44 will infer
connection currents from part data and circuit context. Until then the design draft uses
explicitly supplied synthetic values to exercise the consumer.

**Open design choices.** Lee may settle these, or the implementer may propose a working
assumption and record it.

- Per net or per connection. Lee said "each connection": the branches of one net can carry
  different currents (a rail's trunk against its taps), which a figure per net cannot say.
- From current to width: which rule (IPC-2221 and IPC-2152 are the usual candidates; neither was
  read for this), and with what copper weight, temperature rise and inner or outer layer.
- Trace or pour: the threshold, the layer, a whole plane or a local pour, its shape round other
  nets, and whether the router writes a zone for KiCad to fill or fills it itself. A zone refill
  through KiCad's IPC API is an undo step of its own (item 7).
- Vias into a pour carry the current too: their count and size follow from the same figure.
- How copper on a pour is checked against current. A pour has no track width. What limits it is
  whichever is smallest in the path: a pad's thermal spokes, its vias, or a neck of the filled
  area; these are different cross-sections and are not to be added together. Copper shared by
  several branches carries the sum of their currents, so a check pad by pad is not enough: it
  needs a model of where current enters and leaves the net, which the input does not give today.

**Do.**
- [ ] **Evaluate a steady-state trace-heating estimate for the pre-route width preview.**
  For a uniform track carrying a known continuous current, use its finished copper width `w`
  and thickness `t` to report resistive loss per metre, `I²ρ/(w t)` (SI units). Trial the
  supplied graphic's empirical fit `I = K sqrt(t) w^0.64 sqrt(ΔT)`, with `t` and `w` in mm,
  `I` in A and rise above ambient in K. Invert it for a candidate width. As an arithmetic
  test, `K = 3.3`, `t = 0.070 mm`, `w = 1 mm` and `ΔT = 60 K` should give about `6.8 A`;
  the inverse should recover `1 mm` from the unrounded current. The 60 K rise is a fixture.
  Require a design limit from the caller.
  - Compare predicted widths with independent IPC-2152 conductor data at multiple widths,
    copper thicknesses and layer positions. Record stackup, nearby planes, cooling conditions,
    valid range and the worst width underestimate before proposing any routing default.
    [IPC-2152 test conditions](https://www.electronics.org/system/files/technical_resource/E7%26S22_03.pdf)
  - Show the assumptions beside the estimate. Leave unsupported cases unresolved and preserve
    all hard width floors. For parallel tracks, vias, neck-downs and pours, use item 45 to
    examine current sharing and local heating. The graphic's layer-count multipliers came
    from one simulated board and cannot establish how much current each path carries.
- Read a current per connection and, before routing, turn it into a width for that connection or
  a pour for its net. If the decision above settles on a figure per net instead, every connection
  of the net is sized for the net's figure: no branch is assumed to carry less. A board that gives
  no currents routes exactly as it does today.
- Choose a pour where the current needs one, and where one pour would replace enough traces even
  at low current; route what is left of such a net as connections into the pour.
- Leave room for thermal spokes around pour-net pads on the pour layer.
- After routing, flood each pour's free area on the grid and connect any pad the flood does not
  reach.
- Check the pour's clearance to routed tracks of high-clearance classes, so KiCad's refill does not
  eat the margin.
- Neck-down that tapers in steps, with a per-class maximum neck length.
- Report, per power net, the narrowest copper on its route. Where currents are given, report it
  per connection as well, beside the width that connection's current needs: a net's branches can
  carry different currents, and one figure per net cannot show that each is met.
- Check the copper of a net served by a pour against its currents, by the method the decision
  above settles: the narrowest-width report does not cover it.

**Tests.** A pad cut off from its pour gets connected; a spoke is kept clear; the narrowest-width
report on a known board. A connection given a current gets at least the width that current needs,
and the report shows it per connection (two branches of one net with different currents, each
checked); a net chosen for a pour has every pad connected; a net chosen for a pour only to save
traces has fewer routed connections than without it (a pour chosen for current need not: a pad
off the pour's layer still gets its own stub to a via, `docs/ARCHITECTURE.md`, "Plane fan-out");
a pour whose copper is too small for its currents is reported, by the check once it is decided;
a board with no currents gives the session it gives today.

**Done when.** On Lee's boards: 0 new DRC after refill, 0 pads isolated from their pour, every power
net's narrowest width reported, and, where currents are given, every routed connection's
narrowest copper reported beside the width its current needs, with none narrower, and every
net served by a pour passing the pour check once it is decided. Routed counts and DRC do not show
these: they need the reports.

### Phase E: platform, GPU, release

### 18. KiCad 11 readiness: the harness without SWIG

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#212` `8a723a95`, Step `P4`):** Added SWIG-free pure-Python + `kicad-cli` harness backend (`tools/kicad_noswig.py`) with unit and round-trip tests (`tests/python/test_no_swig_harness.py`) so export, import, DRC and scoring run without `import pcbnew`. Remaining migration of `tools/compare_routes.py` and `tools/connectivity_score.py` is tracked in item 89.

**Why.** Finding 5 and F2. When KiCad 11 ships, the harness, the gate and the SWIG plugin stop
working.

**Do.** Check the state of KiCad 11 at the time (F1 says its `kicad-cli` and IPC API gain headless
use and export; confirm that DSN export and SES import are among them). Then:
- if they are, switch `tools/kicad_roundtrip.py` and `tools/rule_corpus.py` to them;
- otherwise reuse item 7's exporter, and write a `.kicad_pcb` writer for tracks and vias to replace
  the SES import. Validate pad for pad against the SWIG path on every corpus board.
- If item 3 shows export and import are a large share of a small incremental run, the native writer
  is worth doing for speed alone.

**Tests.** Both paths produce the same DSN and the same routed board on the gate boards.

**Done when.** The gate and the full benchmark run with no `import pcbnew`, on KiCad 10 and on the
current KiCad nightly, with results on KiCad 10 identical to the SWIG path.

### 19. GPU backend spike, with a go/no-go

**Status:** done 2026-11-28

**Result (2026-11-28).** **No-go** for a GPU backend on today's 29-board corpus (up to `video`'s
`3445 × 1181 × 4` grid and 1,458 connections) against StudyPC's 16-core Ryzen 9 9950X3D2 CPU,
written up with full StudyPC measurements and fresh KiCad 10.0.8 DRC receipts in
[docs/GPU_SPIKE.md](GPU_SPIKE.md) and
[bench/profiles/2026-11-25_item19-gpu/wide-batch/README.md](../bench/profiles/2026-11-25_item19-gpu/wide-batch/README.md):

- **Exact bit-identical v0.1 GPU (7 mechanisms, StudyPC RX 9070 XT `gfx1201`):** Every mechanism
  missed both the `≤ 41.997 s` whole-`video` bar and the half-phase bars — backward distance fields
  and via masks across 348 trials on all 29 boards (fastest HIP `video` `136.528 s`), wavefront /
  directional Dijkstra (`408.3 ms` vs `301.6 ms` 1-core CPU, `1.062×` equal-cost batch width),
  shallow 480-pop resident prefix (`260.100 s` modeled floor), full resident adaptive suffix on
  window 19,903 (`14.585 s` single window vs `4.523–7.435 s` allowed for all 6,866 suffixes),
  intra-window parallel expansion batching (`≤ 4.07` oracle / `1.84` online pops/batch), exact A*
  read-set negotiation lookahead (`42.884–46.113 s` unlimited 1× worker floor), and second-chance
  lookahead (`124.823 s` 1 replica, `119.027 s` 7 replicas).
- **Relaxed bit-identical wide-batch GPU (StudyPC RX 9070 XT vs 24T Ryzen 9 9950X3D2):** True
  Jacobi wide-batch (`self` own-stamp subtraction, `K=4` hash waves, wave-0 power-net
  co-scheduling, batched `second_chance` and `cleanup`) exposed 60–130+ independent nets per wave,
  yet RX 9070 XT remained disjointly slower than 24T CPU under both VRAM-resident wavefront A*
  (`102.71 s` GPU-primary `4.2×` slower in negotiation; `43.03 s [40.22–46.38]` concurrent hetero
  vs `34.35 s [33.65–36.75]` 24T CPU, caused by `2.3–2.7×` band inflation and `9.13×` median /
  `23×` p90 CU straggler skew) and zero-atomic deterministic GAMER alternating X / Y+45° / Z sweeps
  (`98.64–109.72 s` GPU-primary, `43.14–44.21 s` hetero, `~10×` dense fine-window cell updates).
- **Non-maze-search GPU avenues:** A 22-run omniscient `hist_ + init_pres` warm-start oracle on
  `video` (`mac_oracle_hist_warmstart.json`) bounded `8×8` coarse congestion predictors (GPU PDHG
  multi-commodity flow duals or GPU U-Net / Flow-Matching) to `≤ 1.07×` at zero GPU cost
  (`39.83 s` vs `42.63 s` at `1,350/1,458`; `43.27 s` = slower at `1,352/1,458`); 29-board
  `static build` (`2.54 s`) and `smoothing+export+verify` (`0.34 s`) are too small to matter; an
  independent Parallel Deep Research review ([parallel_deep_research_gpu.md](../bench/profiles/2026-11-25_item19-gpu/wide-batch/parallel_deep_research_gpu.md))
  confirmed no published 2019–2026 GPU method beats the `34.35 s` 24T CPU baseline on today's
  boards; and empirical `endgame`/`repair` instrumentation + free oracle replay
  (`mac_endgame_repair_profile.json`) proved embedded geometry is only `0.19%–1.2%` of board time
  and `94.9%` of `video` `endgame` is accepted single-pass A* (`1.1%` rejected, `0` trims/clashes).
- **CPU follow-up discovered:** On StudyPC, the wide-batch **CPU** router achieved
  **`34.35 s [33.65–36.75]`** on `video` (`3.77×` vs `129.40 s [129.03–135.21]` scalar; `neg`
  `15.43 s` = `5.46×`, `sc` `5.40 s` = `4.40×`, `1,352/1,458` `+5`, `0` new DRC, byte-identical
  across `16T/24T/32T` and macOS) and **`165.14 s` vs `554.85 s` (`3.36×`)** across all 29 boards
  (87 deterministic StudyPC trials, `+81` net connections, `0` new StudyPC Windows KiCad 10.0.8 DRC
  violations on all 29/29 boards), while `75.3%–100%` of `repair` time (`~51 s` across 29 boards)
  is failed single-net A* attempts directly parallelizable on CPU. Productizing wide-batch CPU and
  parallel CPU repair moves to a dedicated CPU plan item and pull request.
- **Ray-query clearance index (follow-up, 2026-11-29):** A persistent Vulkan ray index that answers
  the edge cache's static clearance misses (`KR_PERSISTENT_RT`, off by default) made `video`
  slower: median `170.822 s` against `154.821 s` on the CPU (`+10.3%`), with identical sessions.
  Asynchronous batches gave `165.64 s` against `168.93 s` over six rounds, inside the spread
  between rounds. This agrees with the no-go:
  [bench/gridless_rt/PERSISTENT_VIDEO.md](../bench/gridless_rt/PERSISTENT_VIDEO.md),
  [bench/gridless_rt/ASYNC_VIDEO_SIX_ROUNDS.md](../bench/gridless_rt/ASYNC_VIDEO_SIX_ROUNDS.md).
- **Reopen threshold:** Large multi-layer boards (`≥ 8–16` layers, `≥ 5,000–20,000` connections,
  `≥ 1,000` simultaneous independent nets or active conflicting connections per wave), benchmarked
  end-to-end against the multi-core CPU wide-batch router.

Earlier preliminary notes: a [preliminary GPU correctness experiment](../bench/profiles/2026-11-25_item19-gpu/README.md)
on 2026-11-25 compared a WGSL distance field with the CPU on 40 synthetic windows. On both
Apple M5 Max (Metal) and Radeon RX 9070 XT (Vulkan), all 1,371 lookups matched when the CPU
exhausted each window. With its production stopping policy, the same 22 lookups differed.
A second kernel reproduced the CPU stopping key, settled order and lookup bits on both GPUs
for the original 40 windows and four boundary cases. An [ordered replay of three real video windows](../bench/profiles/2026-11-25_item19-gpu/video/README.md) matched all CPU field bits and took longer on the PC in each case. A parallel frontier reproduced two windows but overran the settled set on the budget-limited window.
A [native Vulkan via-table screen](../bench/profiles/2026-11-25_item19-gpu/native-via/README.md) preserved three complete sessions and KiCad results. Its video process times overlapped the CPU's range. Early device setup improved the preparation stage on video, coldfire and flat_hierarchy in a [29-board stage test](../bench/profiles/2026-11-25_item19-gpu/native-via/stages.md). A [live forward-search kernel](../bench/profiles/2026-11-25_item19-gpu/forward-batches/README.md#whole-routes-on-studypc) reproduced 753 video windows and the complete session. The three-run medians were 120.236 s on the CPU and 140.328 s with offload. The [dynamic via-occupancy screen](../bench/profiles/2026-11-25_item19-gpu/dynamic-vias/README.md) also preserved all three boards' sessions. Video took 121.611 s on the scalar CPU and 136.190 s with GPU tile fills. A [sample of the live heap](../bench/profiles/2026-11-25_item19-gpu/heap-lookahead/README.md) found that 62.2% of pops at positions 65–256 still matched a label in the first 256 candidates, supporting a test of preparing neighbours ahead of the CPU.

**Why.** It is in the project's name, and it is worth building only if it beats a CPU that items 8
to 13 have made several times faster. The decision rule is fixed in advance.

**Do.**
- From the profile after phase C, pick what would move: wavefront expansion within a window, many
  independent connections at once, or the distance fields of items 9 and 10.
- The initial replay used Vulkan compute and wgpu. At Lee's request (2026-11-25), the
  experimental C++ build selects HIP/ROCm on AMD (TheRock on StudyPC), Metal on Apple,
  CUDA on NVIDIA and oneAPI Level Zero on Intel. The first integrated operation prepares
  destination prices. [Native engine build and hardware checks](../experiments/native_gpu/README.md).
- The GPU result must be bit-identical to the CPU's (integer or fixed-point costs).
- Count transfer and setup time.

**Tests.** The kernel against the CPU reference on random windows.

**Done when.** Go only if end-to-end time on video drops at least 3x on Lee's PC with identical
output. Otherwise write up the no-go with the measurements in `docs/` and stop. Either outcome
completes the item.

### 20. v0.2 release

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `CMakeLists.txt` still gives the version as `0.1.0` and the release workflow last ran on 2026-11-24.

**Do.** Release zips for Windows, Linux and macOS; the IPC plugin packaged for KiCad's Plugin and
Content Manager with the router inside; `docs/USER_GUIDE.md` rewritten around the incremental
workflow; F11 (links in the zipped README that point outside the zip); the benchmark table re-run
alone on the VM against the latest of every other router (record 0013 did this on 2026-11-19, with
pcb-routing added, and replaced the provisional KiCad Routing Tools result); a changelog from the
history records.

**Since 2026-11-21 (decision 24; noted by the revision of that evening).** "On the VM" is
replaced: the release's benchmark table is a record of the PC series (item 35), and the other
routers' rows in it are made the way Lee chooses in decision 28.

Before qualifying the release, finish the live plugin check (item 7, `P1`). Item 88 is done.

Release gates: a green run of item 26's full gate (`.github/workflows/full-gate.yml`, started by
hand: Actions, full-gate, Run workflow) at the commit being tagged, and a green release dry run
(item 21) at that commit. Neither is waited for during ordinary work.

Housekeeping before the tag: decision 8 (the two remote branches), remove the "Claude VM" deploy key
when it is no longer needed, bring the clone on Lee's PC up to date.

**Tests.** The packaged plugin imports from the zip on a clean interpreter; the tag check of item 2.

**Done when.** The release candidate is built and checked, and Lee has tagged `v0.2.0`. The plugin
installs from the zip on a clean KiCad 10 on Windows.

### Phase F: added on 2026-11-19

These six come early in the order of work (section 4); they are placed here only to keep the numbers.

### 21. Checks that nothing performs, second round

**Status:** done 2026-11-19

**Why.** Findings G1, G2, G3 and G6. Same reason as item 2: each is something the project relies on
and no machine verifies, and the speed items change output on purpose.

**Do.**
- G1: build the `KR_FUZZ` harness in CI with Clang and run `fuzz_dsn` over `fuzz/corpus`, then for
  a fixed number of runs with a fixed seed, so the step is repeatable. A crash fails the job and
  uploads the input.
- G2: start both weekly gates by hand on `main` (Actions, Run workflow) and record the result in
  the pull request. If either is red, fix the cause or the baseline first and say which. Then add
  path filters (decision 14): `planner-gate.yml` also runs on a pull request that touches
  `src/router_escape.cpp`; `incremental-gate.yml` on one that touches `src/existing.cpp`,
  `src/existing.hpp` or `src/router_incremental.cpp`. Neither becomes a required check.
- G3: a dry run of `release.yml` through `workflow_dispatch`: build all six zips (a command-line
  zip and a plugin zip per platform), upload them as workflow artefacts, and skip the publishing
  step, so nothing is released and no tag is made. A step unpacks each zip and checks what that
  kind holds. The command-line zip: the binary, which must print the version in `CMakeLists.txt`,
  with `README.md`, `LICENSE` and `NOTICE`. The plugin zip: `LICENSE`, `NOTICE`, the plugin's
  Python files and `kicad_roundtrip.py` under its `hyperroute` folder, and the binary under that
  folder's `bin`, printing the same version. The plugin zip has no README.
- G6: remove the 150 ms sleep in `tests/test_router.cpp`: wait on the condition with a deadline, or
  make the cancel poll interval a parameter the test sets.
- Drift checks in `tests/python/test_briefs.py`, each with a unit test of its parser: the seven
  required checks `AGENTS.md` names are job names in `ci.yml`; every `src/*.cpp` is named in
  `docs/ARCHITECTURE.md` or in the file map of `src/router_internal.hpp`; every folder under
  `docs/research/` has a row in its README.

**Tests.** Each check is shown to fail once on a scratch commit, with the failure text in the pull
request, as in item 2.

**Done when.** All are in CI and green, each has been seen red once, and both weekly gates are green
on a commit of `main` at or after `bc2da3e`.

**Result (2026-11-19).** All five parts are in. What each found:
- **G1, the fuzz harness: it found a defect on its first run.** A new `fuzz` job in `ci.yml` builds
  the harness with Clang, replays `fuzz/regressions` and `fuzz/corpus`, then runs 20,000 mutations
  from seed 1 (22 s on the 2-core VM). Within the first 20,000 runs here the harness stopped on an
  allocation of 3.7 GB: one existing track with an end 25 m from the board made the pull-tight
  index (`DynamicIndex` in `src/smooth.cpp`) size its bucket table over the whole span. The static
  index already had a bound; this one did not. Both now take their table from one function,
  `bucket_grid` in `src/obstacles.cpp`: at most 4 million buckets, counted in doubles so that no
  extent overflows an int. It gives the same table as before for every area the old bound
  accepted, so no route changes. The input is `fuzz/regressions/far-existing-track.dsn`; two unit
  tests cover the function and a board with tracks 25 m away each way. With the old sizing put
  back, that board's test fails with `std::bad_alloc` under a 2 GB limit.
  - Learnt: keep slow inputs out of `fuzz/corpus`. With that input as a seed, 5,000 runs did not
    finish in 280 s; without it 20,000 take 22 s. Hence the separate `fuzz/regressions` folder.
  - Lee made the job a required check on 2026-11-19, so `main` now requires eight.
- **G2, the weekly gates.** Path filters as decision 14 says. Both gates were started by hand on
  `main` at `ccd8488` and passed (the planner gate and the incremental gate, each on coldfire),
  and both passed again on pull request #26, which they now run on because it edits them. So
  coldfire with `--escape-planner` and the coldfire re-route are confirmed on the router as it
  stands after items 6 and 8.
- **G3, the release dry run.** `release.yml` runs by hand and on a pull request that edits it or
  the two tools it calls; only a pushed tag reaches `publish`, which alone may write to the
  repository. A new tool, `tools/check_release_zip.py`, checks each zip against its own kind's
  contents and, in the job that built it, unpacks the binary and runs `--version`; a `verify` job
  checks the six as a set.
- **G6.** `RouterOptions::cancel_poll_ms` (100 by default). The endgame test sets it to 0 and no
  longer sleeps; a second test counts polls at 0 and at one hour, with no clock in either.
- **Drift checks.** Three, in `tests/python/test_briefs.py`. None found drift on its first run:
  the required checks `AGENTS.md` counts match `ci.yml`'s jobs, every source file is named in
  [ARCHITECTURE.md](ARCHITECTURE.md), and every research folder has its row.
- **Seen red in CI**, on one scratch commit of pull request #26 (`2c4ab43`, reverted in the same
  pull request, which quotes each failure): the release build on a README copied into the plugin
  zip; the `fuzz` job's replay on the old index sizing, with the same 3.7 GB allocation; and the
  three drift checks on a wrong count, an unnamed source file and a research folder with no row.
  The zip checker's other faults are seen through its unit tests.
- **What the far-track unit test does not do.** With the old sizing it still passed in the
  `build-test` jobs: a runner with memory to spare simply makes the 3.7 GB table. It fails only
  under a memory limit. The check that holds on any machine is the `fuzz` job's replay, with
  libFuzzer's 2 GB limit, and the unit test of `bucket_grid` itself.
- **Review (Codex and Copilot, five threads, all valid and fixed).** Undefined behaviour did not
  stop the harness: the fuzz build now has `-fno-sanitize-recover=undefined`, as the sanitizers
  job has. The two new router tests lacked `copper_connected()`; both have it, and the far-track
  comparison now covers vias, layers and widths.
- No benchmark record: the routing of every board in the benchmark is unchanged (their bucket
  tables are far under the bound), and the gate, determinism and the golden hashes confirm it on
  the boards they cover.
- **Follow-up (2026-11-20): a second far-copper defect.** The `fuzz` job on pull request #32
  stopped on undefined behaviour: an existing track ending 2e14 um off the board made the router's
  cell index (`to_cy` in `src/router_internal.hpp`) cast 1.7e12 to `int`. The same cast before a
  clamp was in `SpatialIndex::cx`/`cy` and the pull-tight index (the "not reached" case noted
  above). All five now go through `detail::floor_to_cell` (`src/obstacles.hpp`): floor, saturated
  at plus or minus 2^30, NaN to the low end. Every in-range value is unchanged, so no route moves.
  The input is `fuzz/regressions/far-wire-cell-index.dsn`, with a unit test of the function and a
  router test of the board. Why `main` passed and #32 did not with the same seed: the harness gives
  each input `time_limit_s = 1`, so how far a run gets, and so its coverage and the mutations that
  follow, depends on the runner's speed. The job is deterministic in its inputs, not in its path.

### 22. Re-baseline the profile; thread sweep on the PC

**Status:** done 2026-11-20

**Why.** Finding G5, and the part of item 3 that was never run. Items 9, 11, 12 and 13 promise
gains "against now"; this fixes what "now" is.

**Do.**
- On the VM, alone on the machine: re-measure [PERFORMANCE.md](PERFORMANCE.md) at today's `main`
  for the 8 demos, StickHub-rules and interf_u-rules (since item 25 the StickHub-rules meant here
  is `tools/rule_corpus.py --sealed`'s StickHub-rules-sealed; item 25 re-ran both at `f8c6c7b` and
  got item 3's expansions exactly). On the 8 demos, expansions must equal record
  0012's; if they do not, stop and find out why before anything else. Record 0012 does not hold
  the two rules boards: their reference is the page's own figures from item 3 (16,362,627 and
  72,284,936 expansions). Nothing since has been shown to leave those two unchanged, so a
  difference there is not a stop: record the new figure and find which merge moved it. Record
  seconds per phase and the cost per expansion.
- Write the absolute figure beside each relative target in items 9, 11, 12 and 13 of this file.
- On Lee's PC, in a linked session with the clone's folder connected: the thread sweep
  (`tools/bench.py --threads 1,2,4,8,16`) on interf_u, coldfire and video;
  `tools/determinism.py` at 1 thread against all cores; the PC's core count, into decision 2.
- No routing change, so no history record.

**Tests.** Tests for any tool change; otherwise none.

**Done when.** The page is dated at the new commit; items 9, 11, 12 and 13 carry absolute
denominators; the PC sweep is recorded, or recorded as not yet run
with the reason.

**Result (2026-11-19): the VM half is done; the PC half is not yet run.**
[PERFORMANCE.md](PERFORMANCE.md) is measured again at `f8c6c7b` (#27 and #28, merged after it,
changed nothing under `src/` or `include/`), with a Release build of sources identical to that commit's, the ten boards in one job under
a machine lock that excluded other builds and routing; light editing sessions were present.
- **The work is unchanged.** All 8 demos expand what record 0012 holds, phase by phase
  (1,556,678,112 in total), with the same routed counts and vias and 0 new DRC. The two rules
  boards expand exactly item 3's figures (16,362,627 and 72,284,936), so no merge moved them and
  there was none to find.
- **Seconds.** The 8 demos take 956 s of router time (item 3: 1,282 s; record 0012, the same
  routing earlier the same day: 887 s, so the VM drifts by about 8% here). video 665 s, coldfire
  251 s, interf_u 25.3 s. Negotiation is 330 s of video and 109 s of coldfire; half of video's
  time and 56% of coldfire's come after it.
- **Cost per expansion** (new in the page, per board and per phase): 0.56 µs on video, 0.85 µs
  on coldfire, 0.39 µs on interf_u, against 0.78, 1.07 and 0.53 at item 3.
- **Found: item 8 did nothing for the high-clearance board.** StickHub-rules takes 246.9 s
  against 250.4 s, at 15.1 µs an expansion, and stamping is 1.8 s of it. Item 10's hypothesis
  holds on this board; the figures are in item 10.
- **Found: a second thread gains nothing on this VM.** interf_u 25.3 s at 1 thread and 24.4 s at
  2; video 660.8 s and 664.6 s, with byte-identical sessions on both. Why video's 24% of batched
  expansions gains nothing is not measured.
- **The cost of the failed searches among the ten costliest of each board:** 77.7 M expansions
  over twelve searches, 3.2% of video's total and 13.7% of coldfire's. That is not what item 23's
  memo would save, nor a lower bound on it: the first search of each kind still runs, and the
  list holds no search identity. The saving is unmeasured until item 23's counters exist.
- Items 9, 11, 12 and 13 carry their absolute figures, and item 10 its measured starting point.
  Item 11's denominator is item 9's result, which does not exist yet, and the others move if
  an earlier item lands first; each text says what replaces what.

**Not yet run: the PC half.** The thread sweep at 1, 2, 4, 8 and 16 threads on interf_u, coldfire
and video, the determinism check at 1 thread against all cores, and the PC's core count
(decision 2). The reason: they need the Windows build run on the PC itself, and the shell a
session gets there is a 2-core Linux machine, not Windows (section 6). No VM figure stands in for
a PC figure anywhere. The commands for Lee are in PERFORMANCE.md, "On Lee's PC"; they were
written from the tools' usage text and have not been run on Windows.

**2026-11-20: a session can now run the PC half.** A session linked to the PC had a command tool
that runs on Windows itself (decision 2 has what it read: 16 cores, 32 threads). Nothing was
built or run. For the session that takes it:
- Check first what you have: `(Get-CimInstance Win32_Processor).NumberOfLogicalProcessors` must
  say 32. The device shell says 2: do not measure there.
- `git pull` in `D:\github\hyperroute` only with a clean tree (the clone was nine merges behind
  on 2026-11-20); build Release in a folder outside the clone. Only MinGW `g++` and a `clang` were
  on the path; CI's Windows job names its compiler in `.github/workflows/ci.yml`: say which was
  used. (Since 2026-11-21 a session may install or upgrade a toolchain there: decision 24.)
- KiCad on the PC was not looked for. The sweep needs only DSN files: export them on the VM, or
  on the PC if KiCad 10.0.8 is there, and say which.
- Sweep 1, 2, 4, 8, 16 and 32 threads. The processor has two groups of eight cores with
  different cache sizes: record the figures as measured and do not pin threads.
- The PC may be in use while it is measured (decision 24; `AGENTS.md`, "Speed is measured on
  Lee's PC"): no idle slot is needed. Then at least three runs of each thread count, interleaved
  and not in a fixed order, with the median and the range reported, and a note that the machine
  was in use. One router at a time all the same: two rows run together inflate each other.

**Why `in progress` and not `done`.** The **Done when** is met as written: it allows the sweep to
be "recorded as not yet run with the reason". But the third step of **Do** is not done, and it
has results nothing else carries (the sweep table, the core count, the 1-thread figures items 12
and 13 divide by). Item 3 was closed in exactly this state and this item had to be created to
pick its sweep up again; item 7 stays `in progress` for its PC check on the same ground. So the
item stays open for that step alone. **Nothing waits for it:** items 23, 9, 10 and 12 depend on
this item for the VM figures above and can start. What closes it: Lee runs the commands and the
results go into PERFORMANCE.md and decision 2. If Lee prefers `done` with the sweep left to
decision 2, that is a change to the status here, in the table and in the order of work.

No tool changed, so no test was added; no routing changed, so there is no history record.

**Result (2026-11-20, evening): the PC half is run, and the item is done.** The sweep at 1, 2, 4,
8, 16 and 32 threads on interf_u, coldfire and video, the determinism check on interf_u and
coldfire, and the core count are in [PERFORMANCE.md](PERFORMANCE.md), "On Lee's PC", and in
findings H8 and H9 of section 1. In short: the Windows build routes exactly what the Linux build
routes; more threads give video 1.16x to 1.24x and the other two nothing measurable; and one run
per count on a PC in use cannot resolve less than about 20%. Not run: video's determinism check
(three more runs of six minutes), and no repeat of any count except coldfire at 1 and 8. The
paragraphs above that say the PC half is not yet run are kept as the record of 2026-11-19.

### 23. Exact savings: a search memo by hash, and a Prim distance cache

**Status:** done 2026-11-20

**Why.** Point 3 of the 2026-11-19 reassessment and finding G7. Both are exact: they remove work
without changing which path a search returns.

**Do.**
- **The change stamp.** Give the grid a cheap stamp: a counter per coarse cell, raised by every
  stamp, unstamp and history update that touches it. A search's stamp is taken over the coarse
  cells its window covers. A search's identity is its net, its source and target sets, its mode,
  its window and that stamp.
- **Measure first, over every search.** `--profile-searches` lists only the costliest N with
  their net, phase and size: it has neither the endpoints nor any state, so it cannot tell a
  repeat from a new question, and a top-N list cannot give a share of the total. Add counters to
  the report instead: failed searches, and failed searches whose identity was seen before, each
  with their expansions, per phase. If repeated failures are under 3% of total expansions on both
  video and coldfire, record that here, keep the counters, and build only the Prim cache.
- **Failed-search memo.** A failed search is remembered by its identity. The same identity again
  returns failure without searching.
- **Budgets.** Budgets are counted in expansions, so a skipped search moves where a budget runs
  out. Charge a memo hit nothing, show per board whether any session changes, and update the gate
  baselines where it does.
- **Prim cache.** Cache pad-to-pad distances in `route_net_from` (item 8 measured `hypot` at about
  3% on video).
- Added 2026-11-20, from Lee ("record searches already done using hashes and avoid repeating
  work already done"):
  - **Key every search by a hash of its identity**, in one table for the run: a 64-bit hash
    computed by our own function, never `std::hash`, whose value differs between standard
    libraries. On a hit compare the whole identity, or prove in a test that a colliding entry
    cannot be returned: a collision that answered the wrong search would change the output
    silently.
  - **Count repeated successful searches too**, with the same counters: a net ripped up and
    routed again with nothing changed in its window asks a question already answered (clean-up
    and both second chances re-route nets). If their share passes the 3% that the failed ones
    are held to, remember the path as well and return it without searching. That is exact for
    the same reason: the same identity and the same stamp give the same search.
  - Bound the table by a fixed number of entries, with a fixed rule for what is dropped, so
    that memory and output do not depend on the machine. Count hits, misses and drops in the
    report.
  - The table is read from several threads once items 27, 12 and 13 land: a hit must not depend
    on which worker asked first. Say how that holds.
- Added 2026-11-19 (evening):
  - Count the chain apart: failures in the corridor search, the window search and the
    fallback-window search, with their expansions, per phase. A failing connection runs all
    three (read in `route_net_from`).
  - **A failure that never met the window's edge.** Hypothesis, ours and from no source: if a
    window search empties its open list, was not stopped by a budget, and expanded no node on
    the window's boundary, a larger window reaches the same nodes and fails too, so the
    fallback search can be skipped. Prove it with the on-and-off test below before relying on
    it; count how often it applies first.

**Output.** The Prim cache: identical. The memo: identical where no budget is reached; otherwise
shown per board.

**Tests.** The memo forgets on stamp, unstamp, a history update, a mode change and a window
change; on random boards with unlimited budgets, sessions are byte-identical with the memo on and
off; `copper_connected()` on every router test.

**Done when.** Total expansions on video and coldfire fall by at least the measured repeat share
less one point, routed counts are not lower, 0 new DRC, determinism green. Or the
memo is recorded as not worth building, with the measurement.

**Result (2026-11-20).** Done, against `main` = `13a9977`. Measured first, with every fallback
run (the full table is in [PERFORMANCE.md](PERFORMANCE.md), "Repeated and failed searches"):
- Repeated failures, by the exact (event) stamp: **video 4.88%** of its fine expansions,
  coldfire 0.00%, every other demo 0.00%. Video is over 3%, so a saving was built.
- Every exact repeat is one case: a connection's fallback search over the same window as the
  window search that just failed (the whole board, outside hard mode). No failure is asked again
  later in the run, exactly, and no search that found a path is (0.00% on every board): a memo
  over the whole run would save nothing more, so none is kept, and paths are not remembered.
- The hypothesis of a failure that never met its window's edge held on every board: 545 such
  failures, and not one of the fallbacks after them found a path. It is proven in the code's
  comment (no expanded node has a neighbour outside the window, so a larger window makes the
  same pushes) and by the on-and-off test.
- By content (a hash of the values in reach, which sees a net unstamped and put back as no
  change), interf_u repeats 12.3% of its expansions in failures and StickHub 3.0%. That key is
  a 128-bit hash, not a comparison: decision 23.

Built:
- **The change stamp** (`src/search_memo.hpp`): per 16 x 16 coarse cell, an event count and a
  linear content hash, in Fenwick trees, noted by `stamp_net` and the history update. Stamping
  costs about the same as before (interf_u, interleaved: 1.24 to 1.37 s against 1.17 to 1.22 s,
  in totals of 26 s).
- **Search identities and counters**: two 128-bit keys per search from our own hash (`mix64`),
  a bounded table of 2^16 sets of 4 that drops the oldest of a full set, and per phase in the
  report (`repeats`): failed, repeated by either key, each link of the chain, interior
  failures, skips, and the skips in the backward direction apart. A search confined to its batch
  window keeps what it sees; the routing thread adds it after the batch in net order, so the
  counts are the same at any thread count (tested at 1 and 4).
- **Fallbacks known to fail are skipped** (`RouterOptions::skip_known_failures`, on): the same
  window as the failed window search, or after an interior failure, from the same sources. No
  hash is involved, so a collision cannot change a route.
- **Prim's distances are cached** per pad as the tree grows.

Measured on the 2-core VM, all 8 demos at default settings: every session byte-identical to
`main`'s; routed counts and DRC unchanged (0 new violations); expansions **video 4.84% fewer**
(1,178,726,653 to 1,121,643,719; the bar was 3.88%), coldfire 0.01% fewer (bar: none, its
share being 0.00%), StickHub 3.31% and interf_u 0.09% fewer, the rest unchanged. Determinism and
the gate are green on the CI gate's boards. Router time, not interleaved: video 631.2 s against
624.9 s for `main` routing the same DSN earlier the same evening; the saving is under the VM's
drift, so read it in expansions. Benchmark record 0014.

Not built, and why: the failed-search memo across the run (nothing exact for it to find); a
memo of found paths (under 3% by either key). Not looked at: whether item 13's parallel
endgame should keep the counts per worker (it can: the batch rule above is the pattern).

### 24. Differential study against pcb-routing

**Status:** done 2026-11-23

**Result (2026-11-23, PR #81, Lee's PC, KiCad 10.0.8; raw tables, legality JSONs, and scripts in
[bench/sweeps/2026-11-23_item24-differential-study](../bench/sweeps/2026-11-23_item24-differential-study/README.md)
and summary in [BENCHMARKS.md](BENCHMARKS.md)).**
Compared HyperRoute (`main` `e5ae357`, after items 9 and 37) against `pcb-routing`
(`21650e7ac40a59227f61a3bc490ce5bcfe2b0678`, explicitly approved on Lee's PC under decision 28;
`--coarse-first --max-states 60000000` on `coldfire`) and `fastroute`
(`368a815bf15d6422f95521b661b408de8fbbaa86`, `--max-time=1200`) across `interf_u`, `StickHub`,
`kit-dev-coldfire-xilinx_5213`, `pic_programmer`, `video`, and `multichannel_mixer-unrouted`.
Prior branch `item-24-differential-study` (`8904128`) was adopted for `tools/compare_routes.py`
(with deterministic footprint/pad ordering, blind/buried via width lookup, and `reverse only`
sub-classification added, plus unit tests in `tests/python/test_tools.py`); prior branch
`wip/item-24-study-data` (`0688e30`) was reviewed and superseded because its Nov 19 runs against
`f8c6c7b` predate items 9 and 37 and lacked `fastroute`, `StickHub`, `pic_programmer`, and
`multichannel_mixer`.

Every **Done when** clause is met:
- **`interf_u` (2 misses on `e5ae357`, down from 6 after item 9):** `/DONE` (`U8-20`–`U9-L11`) and
  `/MA10` (`U5-23`–`U9-C9`) are both routed cleanly by `pcb-routing` (`200/200`, 84 vias) and
  `fastroute` (`200/200`, 45 vias), and both pass fixed-grid `158.75 µm` `T1` (`2/2`, 0 existing
  violations) inside both reference boards. Cause: multi-net PGA/bus congestion & top-layer jam
  (**item 14**). Ripping up `/DONE` + 2 explain blockers on our own board routes `/DONE` cleanly
  (`199/200`, 0 DRC); `/MA10` needs multi-order region re-negotiation so `/OE-`/`/MA0`/`/CS1-` can
  flip to `bottom_copper`. Vias: `77` vs `45` `fastroute` is `42` vs `9` `th_only` (**item 16**).
- **`StickHub` (`224/226` vs `225/226`):** HyperRoute misses `+1V8` (`U1-25`–`U1-28`,
  `U1-28`–`C13-1`), `pcb-routing` routes both cleanly and misses `/U1D+`, and `fastroute` routes
  both (with 9 illegal `0.1124 mm` segments on `+1V8`) and misses `/U5D-`. Every connection is
  routed cleanly by at least one clean router; fixed-grid `T1` routes both missed `+1V8` corner
  links (`5/7`), while `pcb-routing`'s `+1V8` has 4 pad hits at `0.1537–0.1593 mm` under `+10 µm`
  margin (**items 14 and 41**).
- **`coldfire` (all 17 misses on `e5ae357`):** 1 no-blocker budget cut (`GND` `C115-2`, missed by
  `pcb-routing` too -> **item 39**), 6 fine-pitch reverse-only (`U102` pins 18, 29, 44, 45, 46, 54
  -> **items 40, 15**), and 10 fine-pitch copper-blocked (`U102` pins 16, 36, 38, 61, 62, 70, 78,
  84, 95; `U301-46` -> **item 15**). `pcb-routing` routes all 16 fine-pitch misses cleanly (11/15
  nets have 0 `+10 µm` pad hits; 13/16 pass fixed-grid `84.6667 µm` `T1` in at least one reference
  board; 14/16 use `<= 1` via onto a single inner layer).
- **`coldfire` via breakdown (`297` vs `146`, `+151`):** `signal | mid_route` `167` vs `71`
  (`+96`, 63.6%), `plane` `81` (`59` esc + `22` mid) vs `32` (`20` + `12`) (`+49`, 32.5%),
  `signal | escape` `48` vs `43` (`+5`, 3.3%), `th_only` `1` vs `0`.
- **`pic_programmer` (for item 28 & 16):** `8` of `9` vias are `th_only` (vs `0` `fastroute`, `3`
  `pcb-routing`); HyperRoute spends `93.2%` of its expansions (`4.95M` / `5.31M`) oscillating across
  17 negotiation passes while `fastroute` puts 65% of copper on `bottom_layer` (`+24%` length, 0
  vias).
- **`video` (111 misses):** `#76`'s cause counts (`10` no-blocker, `29` reverse-only, `71`
  fine-pitch copper, `1` congestion) cross-checked against `fastroute`'s `1458/1458` (`199+`
  `track_width` + `1` `clearance`): **40 of 111 (`36%`: 32 fine-pitch, 5 no-blocker, 3 congestion)**
  rely on illegal `< 0.20 mm` track widths; **71 of 111 (`64%`: 62 fine-pitch, 5 no-blocker, 4
  congestion)** use legal `>= 0.20 mm` track widths throughout (**items 15 and 41**).
- **`multichannel_mixer-unrouted`:** exact 40-connection agreement with `pcb-routing` (`160/200`,
  all 40 off board per `#76` / decision 30), `34` vs `16` vias (`signal | mid_route` `16` vs `4`).
- **Amended **Do** lists:** items 14, 15, 16 (and note added to item 28) updated with these
  findings. No router code changed.

**Revised 2026-11-22 (section 1, "the completeness gaps").** Two parts of this item are done by
that evidence and need not be repeated: multichannel's 40 are counted by cause (all 40 have a
pad off the board), and video's 111 misses are grouped by cause with a count per group, as are
coldfire's 18. Items 14 and 15 no longer wait for this item. What is left: the comparison of
routes with pcb-routing and fastroute on interf_u (two connections now, not six) and StickHub
(which connection each router leaves at 225/226), coldfire with pcb-routing's options, the via
breakdown, and pic_programmer for item 28. Items 16 and 41 read it.

**Why.** Point 6 of the 2026-11-19 reassessment. Items 14, 15 and 16 each propose a mechanism from
our own failures. A router that succeeds cleanly on the same boards is direct evidence of what is
missing, and nobody has looked at its routes.

**Do.**
- Route interf_u with pcb-routing at its defaults and coldfire with `--coarse-first --max-states
  60000000` (497 s on the VM), as in [BENCHMARKS.md](BENCHMARKS.md).
- A tool, `tools/compare_routes.py`: given two routed copies of one board, list per connection who
  routed it, and per net the vias, length and layers used.
- For each connection it makes and we miss: is its path legal on our grid, with our margin and our
  clearance model? Which of our nets sit where it runs, and how do its routes of those nets differ?
  Group the causes.
- For vias on coldfire (276 against 146): where ours come from, by net and by cause (escapes, layer
  changes mid-route, plane fan-out).
- Added 2026-11-19 (evening): **video.** It holds 111 of the 177 unrouted connections and
  pcb-routing does not finish it. Run `--explain-unrouted` on video at default settings and
  group the misses by cause, as item 15 plans to; amend item 15 with the groups. Use fastroute's
  routed video as a second reference for connections it makes and we miss. It leaves new DRC
  violations on four boards, so a path of its counts only if it is legal by our model.
- Write the result into [BENCHMARKS.md](BENCHMARKS.md) and amend the **Do** lists of items 14, 15
  and 16 where the study contradicts or sharpens them. No router change in this item.
- Added 2026-11-20:
  - **Work was started and is not on `main`.** Branch `item-24-differential-study` holds
    `tools/compare_routes.py` (commit `8904128`, no pull request); branch
    `wip/item-24-study-data` holds unreviewed text results and scripts. Their raw data was in a
    cloud session and is gone. Fetch both by name, review them as someone else's work, and
    continue from them or say why not.
  - **fastroute is a second clean reference on interf_u**: 200/200 with no new DRC violation in
    22.8 s and 47 vias, against our 194 in 26.3 s and 67 vias (record 0013). Compare its routes
    of the six connections we miss as well as pcb-routing's.
  - **pic_programmer for item 28**: fastroute routes it in 0.54 s with no via and no violation;
    we take 4.4 s and 9 vias. List where our routes differ, for item 28 to read.
  - **multichannel's 40.** The plan counts them as parts outside the outline and unroutable.
    Freerouting connects all 200 with 73 new violations. Check each of the 40 with
    `--explain-unrouted` and say how many are outside the outline and how many are not.

**Tests.** `tools/compare_routes.py` on synthetic board pairs; coverage as `AGENTS.md` asks.

**Done when.** Each of interf_u's six missing connections, and each coldfire connection it routes
and we do not, has a cause and an item; video's misses are grouped by cause with a count per
group; the via difference is broken down by cause; items 14 to 16 say what changed, or that
nothing did; multichannel's 40 are counted by cause (added 2026-11-20).

### 25. Corpus tooling and a synthetic high-voltage stand-in

**Status:** done 2026-11-19

**Why.** Point 7 of the 2026-11-19 reassessment. Item 5 is blocked on Lee; items 10 and 17 need
boards with wide classes, clearances in millimetres and pours.

**Do.**
- `tools/bench.py --boards <dir>`: route any folder of `.kicad_pcb` projects with their own rules,
  scored as the demos are (moved here from item 5).
- A corpus manifest (board, layers, classes, largest clearance, pours) and a history series separate
  from the demos.
- Fix `tools/rule_corpus.py` so the high-voltage rule does not land on two pins of a fine-pitch
  part, and keep the old layout as a second, deliberately hard case (moved here from item 10).
- A stand-in set made from the demos by `tools/rule_corpus.py` (decision 15): a wide power class
  and a high-clearance class at two steps each, on at least three boards, one of them with pours
  kept. **Every table, record and page that shows these boards says "synthetic".** They are not
  evidence about Lee's boards.

**Tests.** The `--boards` path with a synthetic folder; manifest parsing; the corpus generator's
rule placement.

**Done when.** `--boards` runs a folder end to end with 0 new DRC; the stand-in's results are
recorded in their own series; item 5 is reduced to adding Lee's boards to a folder.

**Result (2026-11-19).** Met, with the router of `f8c6c7b` unchanged. Everything below is about
synthetic boards and says nothing about Lee's.
- `tools/bench.py --boards DIR` routes a folder, each board with its own project's rules;
  `tools/corpus.py manifest DIR` writes its manifest (layers, classes, custom-rule floors and the
  rules the router can't take, largest clearance, widest track, pours, which boards keep their
  pours); `tools/bench_history.py record --series NAME` files the run in `bench/history/NAME/`
  and the page shows it in a section of its own. Old records render byte for byte as before.
- `tools/rule_corpus.py` now gives the HV class to two-pad nets with at least 1 mm between
  their pads and any other net's pad. The two gate boards come out byte for byte the same, so
  no baseline moved. `--sealed` keeps the old choice as StickHub-rules-sealed.
- **The fix did not make StickHub-rules fast.** Sealed (the old layout): 206/226 in 248 s,
  16,362,627 expansions, exactly item 3's run. New layout: 197/226 in 193 s. Series
  `rule-corpus`, record 0001. The sealed pins were not the main cost.
- The stand-in (`tools/rule_corpus.py --stand-in`, decision 15's working figures): pic_programmer,
  complex_hierarchy, interf_u and StickHub, and StickHub again with its pours kept; per board a
  control, POWER at 0.8 and 1.6 mm, HV clearance at 1.5 and 3.0 mm, one factor per board. 25
  boards in 13.4 minutes with `--time-limit-s 180`; 0 new DRC on all 25; one reached the limit
  (synthetic-StickHub-pw16) and is recorded as reaching it. Series `synthetic-hv`, record 0001.
- What it shows about the router, on synthetic boards: a clearance in millimetres makes an
  expansion dearer without adding expansions (synthetic-StickHub: 1.1, 5.1 and 11.4 µs per
  expansion at the control, 1.5 mm and 3.0 mm); a wide class adds expansions and loses
  connections (synthetic-StickHub at 0.8 mm: 2.5x the expansions, 21 connections fewer;
  synthetic-interf_u at 1.6 mm: 6x the time, 23 fewer); StickHub with its pours kept routes
  97 of 128 before any rule is added, against 224 of 226 stripped. The tables are in
  [BENCHMARKS.md](BENCHMARKS.md#the-synthetic-high-voltage-stand-in).
- Not done: no control run with the rules withheld from the router on the stand-in (the rule
  corpus has that for the two gate boards); no other router was run on these boards; the
  stand-in boards are not committed, only the command that makes them, their manifest inside
  each record, and the results (since 2026-11-20 with their sources pinned, below).
- **Follow-up to the six points left open when #30 merged (2026-11-20).** All on synthetic boards.
  - *Boards not committed.* Still not committed. `tools/rule_corpus.py` now pins the sha256 of
    each source file (kicad-demos 10.0.8); `--stand-in` refuses other sources and names the
    files; `--unpinned` runs and says so in the manifest and every record. Each control's note
    carries its source's hash.
  - *Room was centre to centre.* Kept, and named for what it is, a pitch that keeps the class
    off a fine-pitch row. Beside it there is now the *copper gap*: pad copper to pad copper on a
    shared layer, on KiCad's pad shapes, exact to 1 µm up to 10 mm (or the largest clearance asked for, if more). Every variant's note gives
    both. The ordinary corpus still chooses by pitch, so its boards are byte for byte what they
    were and no gate baseline moved.
  - *The 3.0 mm step on nets without the room.* The stand-in chooses by copper gap and makes an
    HV step only where a net has it: 19 boards instead of 25, with no HV board on interf_u
    (largest gap 1.14 mm) or StickHub (0.225 mm). Because the HV boards are now other boards,
    the set is recorded as a new series, `synthetic-hv-gap` (record 0001: 0 new DRC on all 19,
    10.7 minutes); `synthetic-hv` is kept as history.
  - *Item 5's two gaps.* `bench.py --explain-unrouted` adds a table of each pad left and why;
    every run reads its result against the routing the board came with (vias, track length,
    open connections), with a ratio only where both leave the same connections open.
  - *Decision 15.* Still Lee's. The figures are now options (`--power-widths`, `--hv-clearances`).
  - *The "Order of work" list.* Resolved by hand when #32 and then #30 merged.
  - **Found, not fixed:** the ordinary rule corpus puts its 1.5 mm HV class on nets with less
    copper gap than that on four of its five boards, the two gate boards included
    (pic_programmer-rules: /PC-DATA-IN 0.94 mm; complex_hierarchy-rules 2.0 mm, the one with
    room; interf_u-rules 1.14 mm; StickHub-rules 0.15 mm; StickHub-rules-sealed 0.2 mm). Those
    boards test that a rule reaches the router and KiCad's DRC, which they still do, and moving
    them moves the gate's baselines, so they were left. Whether to move them is a decision.
  - Review (Codex, two threads, both valid and fixed): a stand-in made again into the same
    folder with other figures kept the last run's variants, which the manifest then listed; and
    a clearance over 10 mm was held against a gap measured only as a lower bound. Also fixed: a
    test compared a hash of text with a hash of the file, which differ on Windows.
  - Not done: the comparison with a board's own routing is not on the history page (the record
    keeps the figures); `--explain-unrouted`'s extra time was not measured; nothing here was
    run on a real board.
- Review (Codex six threads, Copilot two; all valid and fixed). `--keep-pours` given to
  `bench.py` was not written into the rows; a stored manifest's board facts were trusted even
  after the project or rules changed; an `--out` inside the corpus folder (the default with
  `--boards .`) was read as corpus boards on the next run, and is now refused; a KiCad 10 pour
  on a net named only with digits was not counted as a pour. Then Codex once more: one
  synthetic run would have marked a whole series synthetic; a series is now all synthetic or
  all real (`record` refuses a mix) and each run is rendered as what it is. And three more:
  `tools/rule_corpus.py` now writes a synthetic manifest for its ordinary and `--sealed`
  boards too, so `bench.py --boards` on its folder labels them; the phase and round-trip tables
  of a synthetic run label its boards (the `rule-corpus` series' tables on the history page
  now do); a control copied again no longer keeps a rule file its source has lost. `corpus.for_bench` now reads the facts afresh for every run and
  takes only the settings from the manifest (2026-11-20). The records already made were not
  re-checked against this. And Copilot once more, after `main` was merged in: a results file
  holding rows of two corpora, or of a real and a synthetic one, was filed as one synthetic
  record under the first corpus's name; `record` now refuses it.

### 26. Weekly gate on all 8 demos

**Status:** done 2026-11-19

**Why.** Finding G4. This is also what stops anyone waiting for the big boards: they are checked
on a schedule, and only the release needs a green run.

**Do.**
- A workflow `.github/workflows/full-gate.yml`, weekly and by hand (decision 13): all 8 demos at
  default settings through `tools/ci_regression.py` with a new `FULL_BASELINES` set: routed floors
  by both counts, 0 new DRC, expansions within 5%. Upload the report as an artefact.
- Measure the run on a GitHub runner and set the timeout from it (video takes 627 s on the 2-core
  VM).
- Consider folding `planner-gate.yml` and `incremental-gate.yml` into it as jobs, so there is one
  weekly workflow; keep their path-filtered pull-request runs from item 21.
- `AGENTS.md`: a pull request that changes output updates `FULL_BASELINES` from its own benchmark
  record; a release needs a green run of this workflow at the commit being tagged.

**Tests.** The baseline set in `tests/python/test_checks.py`'s pattern; seen red once on a scratch
branch with a wrong baseline.

**Done when.** One green run on `main` started by hand, one red run seen, and `AGENTS.md` and
item 20 name it as a release gate.

**Result (2026-11-19).** The gate exists, has been seen green and red on a GitHub runner, and has
run green on `main` started by hand.
- **The run by hand on `main`**, after pull request #28 merged as `1be83dc`: run
  [44612338661](https://github.com/lfarrand/hyperroute/actions/runs/44612338661), started through
  the API (`workflow_dispatch`), green, 16 min 59 s for the job, 15 min 28 s of it routing
  (coldfire 231.2 s, video 633.1 s). All 8 demos at their baselines with no new violation: the
  same counts and expansions as the pull request's runs (coldfire 293,643,806 expansions and 516
  of 534 by KiCad's count; video 1,178,726,653 and 1347 of 1458).
- **The workflow.** `.github/workflows/full-gate.yml`: Mondays 04:17 UTC, by hand, and on a pull
  request that edits it or `tools/ci_regression.py`; not a required check. It routes the 8 demos
  with `tools/bench.py --demos` and no time limit, checks them with
  `tools/ci_regression.py --baselines full`, puts the gate's output and the benchmark table in
  the run's summary, and uploads both with the DRC and router reports as the artefact
  `full-gate`. A new push to a pull request replaces that pull request's run.
- **`FULL_BASELINES`, and where each figure is from.** KiCad's count, the expansions and the
  seconds are benchmark record 0012's (fields `routed` with `measure` "kicad", `expansions`,
  `seconds`); record 0013 has the same counts and expansions. The record does not hold the
  router's own count. For the five boards `BASELINES` already gates it is that set's; for
  multichannel (160 of 200), coldfire (525 of 542) and video (1360 of 1471) it is from a run of
  `main` `f8c6c7b` on the 2-core VM under the machine lock, which also reproduced the record's
  KiCad counts and expansions on all 8 boards with no new violation. The first run on the
  runner then gave the same counts and expansions again.
- **Measured on the runner** (`ubuntu-24.04`, pull request #28):
  - green, run [44602524254](https://github.com/lfarrand/hyperroute/actions/runs/44602524254) at `00f1aa1`: 13 min 22 s for the job, 11 min 31 s of it routing
    (coldfire 171.6 s, video 473.9 s);
  - red as intended, run [44606068591](https://github.com/lfarrand/hyperroute/actions/runs/44606068591) at the scratch commit: 16 min 34 s, 15 min 5 s routing (coldfire
    224.2 s, video 615.9 s), on a slower runner, with the same counts and expansions;
  - green, run [44609774375](https://github.com/lfarrand/hyperroute/actions/runs/44609774375) at the pull request's final commit `16cbdbe`: 16 min 14 s (video
    600.7 s).
  The timeout is 60 minutes, and each router run is capped at 1500 s, above video's wall-time
  guard (946 s), so a slow board is failed by the gate with its figures, not cut off by the job.
  Both runners were faster than the VM (video 669 s there the same afternoon).
- **Seen red**, on scratch commit `0a1e371` (video's KiCad floor one too high, coldfire's
  expansions baseline 10% low), reverted by a normal commit in the same pull request:
  `FAIL: kit-dev-coldfire-xilinx_5213: 293643806 A* expansions, 11.1% over the baseline 264279425 (allowed 5%)`
  and `FAIL: video: KiCad counts 1347 routed, floor is 1348`.
  The same commit turned the new unit test red in the `build-test` and `kicad-roundtrip` jobs.
- **Tests.** `tests/python/test_tools.py`: the set is exactly `tools/bench.py`'s 8 demos; it
  agrees with `BASELINES` on the five shared boards; it agrees with the newest benchmark record
  at default settings (so a pull request that records a change of output and forgets
  `FULL_BASELINES` fails `ctest`); the two helpers behind that, on synthetic records.
  `tests/python/test_ci_kicad.py`: the workflow's triggers, its two paths, the pinned KiCad.
- **Also changed in `tools/ci_regression.py`:** given a comparison run (several routers in one
  JSON), it now checks only the rows labelled `hyperroute`. Before, the other routers' rows for
  the same boards would have failed the gate, so a pull request could not take its baselines
  from its own benchmark run as `AGENTS.md` now asks.
- **Not folded: the planner and incremental gates stay workflows of their own.** A path filter
  belongs to a workflow, not to a job. As jobs of one workflow, a pull request touching
  `src/router_escape.cpp` would also start the incremental and full runs (or each job would
  need its own changed-files step), and "run it by hand before merging a planner change" would
  start all three or need an input to choose. Three files with the same 15 lines of install and
  build cost less than that. The three run on the same morning: 03:17, 03:47 and 04:17 UTC on
  Mondays.
- **Not gated here:** determinism on coldfire and video (`tools/determinism.py` routes each board
  three times: about 30 more runner minutes). The small demos have it on every pull request and
  coldfire with the planner weekly. The wall-time guard uses the VM's seconds, which the runner
  beats, so it is looser here than its 1.5x suggests; expansions are the speed measure.

### Phase G: added on 2026-11-20

These three are placed here only to keep the numbers; their place in the work is the order of
work in section 4.

### 27. A worker pool with work stealing, and scheduling by dependence

**Status:** done 2026-11-22

**Taken on 2026-11-22** (pull request #63): step 1, the pool, first.

**Result so far (2026-11-22; `bench/sweeps/2026-11-22_item27-pool-step1/`, and
[PERFORMANCE.md](PERFORMANCE.md), "Item 27").**

- **Measured first, as asked.** video creates at most 1301 threads in a run and coldfire 347; on
  Lee's PC a thread costs about 80 microseconds to create and join (0.7 to wake a parked one). The
  product is 0.10 s of video's 196.6 s: **creating threads was never the cost.** What 32 threads
  did cost was their search state, sized for every thread at the start: 0.05 s to 0.23 s a
  board, which is the whole of the 7% to 24% the four small boards lost at 32 threads.
- **Step 1 is built: one pool for the run** (`src/scheduler.hpp`). `run_batch` hands its batches
  to it; no thread is created or joined per batch; a worker's search state is sized the first
  time that worker routes a net. The report has, per phase, `pool_tasks`, `pool_stolen` and
  `worker_busy_seconds`, and `tools/bench.py --threads` prints the efficiency. Every session,
  expansion count and routed count is `main`'s on the 8 demos at 1 and 2 threads (cloud machine).
- **Step 2 is measured and is a no-go, by this item's own rule.** `--profile-nets` and
  `tools/ready_set.py` replay each pass from one sequential run. The mean number of nets that
  could run at once under the dependence rule is 1.15 on video, 1.03 on coldfire and 1.01 on
  interf_u, with workers to spare: under 2, so step 2 is not built and the cores are left to
  items 12 and 13. The windows overlap in long chains (video's first pass: 371 nets, a chain of
  230). Today's batches are worth 1.07x on video, not the 1.3x that was estimated from the share
  of expansions in batches of two or more.
- **Step 1 on the PC** (three interleaved runs, `main` against `cc8f909`, the PC in use): every
  session identical; at 32 threads complex_hierarchy, multichannel and pic_programmer are 1.15x
  to 1.24x faster and resolved; nothing else is resolved at 1 thread or at 32. video's median at
  1 thread was 9% above `main`'s in those three rounds; five more rounds on video and coldfire,
  with that same binary and the later head, put all three builds' ranges on top of each other
  (video 217.9 s for `main`, 213.8 s and 213.9 s for the pool). It was the machine.
- **Step 3, the scaling sweep at 1, 2, 4, 8, 16 and 32 threads, was not run, for this reason:**
  step 2 is not built, so the only change to sweep is step 1, and step 1 was measured at the two
  ends, 1 thread and 32, against `main` in the same sitting, on all 8 demos. Nothing but the
  three small boards' gain at 32 threads is resolved, and the replay says why: today's batches
  allow 1.07x at most, for any number of threads. A sweep of the counts between would draw the
  same flat line. It is worth running after a change that gives the cores work.

**Read first (2026-11-21, pull request #58).** `stamp_net` in `src/router_negotiate.cpp` is rewritten: it stamps from per-class offset tables (`build_stamp_tables`), marks cells in one shared `stamp_mark_` array cleared from a list, keeps the 2D via maps and their block counts in step inside `add_count` and `add_count_m`, and writes the net's box. All of it assumes one stamping thread, as before. The pool merges with this; a stamp from more than one thread would need its own marks.

**Why.** Lee, 2026-11-20: on a machine with more cores the router must use them, and a core that
finishes early must take work from the others. Findings H2 and H3: threads are made and joined
once per batch, a batch averages 1.43 nets on video, each pass waits for a batch's slowest net,
and everything after negotiation is on one thread, so about 13% of video's work can run beside
anything. Measured on Lee's PC on 2026-11-20 (H8): video gains 1.24x at best, at 8 threads, and
is slower again at 16 and 32; coldfire and interf_u gain nothing that can be measured. Items 12 and 13 each planned their own
batching; they need one scheduler under them, and the cores need work offered to them.

**Do, in three pull requests.**
- **1. The pool (identical output).**
  - One pool for the whole run, in a file of its own (`src/scheduler.hpp`, named in
    [ARCHITECTURE.md](ARCHITECTURE.md)): the workers are started once, each with its own queue; a
    worker takes its own newest task and, when it has none, steals another's oldest. No thread is
    created per batch. `ctx_[t]` stays one per worker.
  - `run_batch` hands the same batches to it, so every session is byte-identical and the golden
    hashes do not move.
  - The standard library only. A scheduling library is a new dependency for three platforms:
    add one only with the reason and the measurement recorded here.
  - The report gains, per phase: tasks run, tasks stolen, and each worker's busy time against the
    phase's wall time. `tools/bench.py --threads` prints the speed-up and the efficiency
    (1-thread time over N times the N-thread time).
  - Count the batches per pass on video and coldfire first, and time one thread's creation and
    join on the PC (it is a time: decision 24): that product is what this step can save, and it
    may be small. Record it.
- **2. Scheduling by dependence (output may change). A hypothesis, ours and from no source read.**
  - In a pass's fixed order, net k may start as soon as every earlier net whose window overlaps
    k's window has been stamped back. Nets are tasks; a free worker takes or steals any net that
    is ready. There is no batch and no wait for a batch's slowest net.
  - The result is that of routing the nets in the fixed order, each clipped to its window, for
    any thread count and any order in which workers happen to finish. Prove that with a test that
    shuffles which worker runs what.
  - A net that fails in its clip becomes a task that waits for every earlier net and runs
    unclipped, instead of being redone on one thread at the end of its batch.
  - **Measure before building:** from one sequential run, compute how many nets would be ready
    at once, per pass, on video, coldfire and interf_u. If the mean is under 2 on video, write
    that up, stop at step 1, and leave the cores to items 12 and 13. A big net's window covers
    the board, and this does nothing about that: item 12 does.
  - Budgets are charged in the fixed order, never in the order of finishing. Nothing may depend
    on the clock, on the thread count, or on which worker ran a task.
- **3. The scaling record.** The "before" exists: item 22's sweep of 2026-11-20 (H8). After
  step 1 and after step 2, sweep again by this protocol, because that sweep could not resolve
  less than about 20% (H9): three runs per thread count, the counts interleaved and not in
  rising order, the median and the range reported, on the PC. **Since 2026-11-21 no idle PC is
  needed and none is asked for** (decision 24): say that the machine was in use, and call a
  difference inside the range of the runs "not resolved". Use item 35's harness.
  Run the "before" build in the same session, interleaved with the new one, so that
  the two are compared on the same evening. 1, 2, 4, 8, 16 and 32 threads on **all 8 demos**
  (decision 24; the first sweep's three boards, interf_u, coldfire and video, are where a gain
  is expected) on Lee's PC, as a table in
  [PERFORMANCE.md](PERFORMANCE.md) with the efficiency and, per phase, the share of time on one
  thread. Sessions must be byte-identical across the whole sweep. The history's schema has no
  place for a sweep: put every run's figures in a folder of `bench/sweeps/`, as the first sweep's
  are, and do not start a history series for it without Lee's word.

**Output.** Step 1: identical. Step 2: changes if built; baselines updated.

**Tests.** The pool: every task runs exactly once; a worker given all the tasks has some stolen;
an exception in a task reaches the caller and stops the rest; cancelling is seen. Identical
sessions at 1 and N threads, and with the worker order shuffled. A synthetic board whose ready
set is wide, and one where a net fails in its clip. The thread sanitizer job.

**Done when.**
- Step 1: at 1 and 2 threads the 8 demos' sessions are byte-identical to those of `main` as
  merged into the branch, expansions equal, and on the PC the times at 1 thread and at all cores
  are not worse on any of the 8 demos beyond the range of three interleaved runs (restated
  2026-11-21, evening: it read "the VM's times are not worse beyond its drift").
- Step 2: the ready-set widths are recorded, with a go or a no-go. On a go: negotiation on video
  in 130 s or less at 8 threads on the PC, routed counts not lower, 0 new DRC, determinism green.
  Measured on 2026-11-20: 260.4 s at 1 thread and 198.6 s at 8 (1.31x), so 130 s is 2x of one
  thread. The 2x is a target, to be restated from the ready-set widths once they are measured:
  if the mean width on video is W, the bar is the smaller of 2x and what W allows. Item 12
  carries the 5x (52 s).
- Step 3: the sweep is in PERFORMANCE.md, or recorded as not run with the reason.

### 28. Convergence of negotiation on the boards that route completely

**Status:** done 2026-11-23

**Un-parked by Lee on 2026-11-22, 18:15 UTC** (parked that morning with item 12, which it follows, with nothing built). Branch `item-28-convergence`, from `main` at `9ecbdb9`: it needs nothing of item 12's code. Each negotiation pass now reports `conflict_nets`, the field this item reads.

**Result (2026-11-23): no candidate kept; done by the second half of its Done when.** PR #77
brings the record of each pass's conflicts (`--profile-nets`: per net, the vertices, their box
and a hash of the cells), `tools/convergence.py` to read it, and the candidates as experiments
behind `--converge` (`two-phase`, `decay`, `spread`, `order`, `soft-margin`, `tail-partial=N`,
`big-partial=N`, `handoff=N`), all off unless named, with the default sessions byte-identical
and no cost of the default path shown on Lee's PC
(`bench/sweeps/2026-11-23_item28-default-path/README.md`). The per-pass record of all 8 demos is
in [PERFORMANCE.md](PERFORMANCE.md), "Item 28". The screen
(`bench/sweeps/2026-11-23_item28-screen/README.md`, counts on Lee's PC at `00546dc`) ran 24
variants, each candidate alone and some in pairs, on all 8 demos:
- pic_programmer's tail is 2 to 4 large nets (GND, `/pic_sockets/VCC_PIC`, `/DATA-RB7`) rerouted
  whole each pass; StickHub's `+1V8` and `+3.3V` are in conflict in all 40 passes, in the last
  five in one small region; interf_u, coldfire and video are not converging when negotiation stops (34, 53 and 187
  nets in conflict in each of the last five passes).
- Every variant that halves pic_programmer (`tail-partial=12` and `=16`, `big-partial=8`, two
  pairs) loses 2 to 9 of StickHub's connections. Every variant that loses nothing (`handoff=2`
  and `=4`, `tail-partial=4` and `=8`, two pairs) falls short: the best, `tail-partial=8`, is
  3,247,528 expansions (0.611x of today's 5,311,093; the bar is 2,987,956), with interf_u,
  coldfire and video byte-identical and StickHub 14% dearer. `order`, `two-phase`, `spread`,
  `decay`, `soft-margin` and `big-partial` each lose connections on StickHub and interf_u.
- So each candidate is recorded as not kept, with its figures, and added to `AGENTS.md`'s
  ruled-out list as a default. Nothing kept changes the default routes, so no DRC was run, no baseline moved
  and no time was taken. pic_programmer stays where it was; fastroute's 0.54 s is a cloud time
  (record 0013) and is not compared with the PC's 0.77 s.
- **A lead, not measured further:** `soft-margin` routes 11 more of coldfire's connections
  (537/543, 14% fewer expansions) and 34 more of video's (1394/1471, 33% more), but 3 fewer of
  StickHub's and 2 fewer of interf_u's; its routes were not checked by DRC. Items 39 and 14 may
  read it as a hypothesis.
- **Not reached:** a speed-up of pic_programmer. Making `tail-partial` safe on StickHub (it acts
  there on the pass-limit tail of two nets that never converge) is the open question; it would
  need a new idea, not a new count.

**Why.** Finding H1 and the gap table: fastroute routes pic_programmer in 0.54 s with no
violation; we take 4.4 s, 92% of it in 17 negotiation passes on a board where every connection
routes. StickHub runs to the 40-pass limit. On interf_u, coldfire and video the last pass costs
as much as the first. Single static knobs are ruled out in `AGENTS.md`; schedules and the shape
of the cost are not, and item 12 carried two such candidates that nobody would have judged on
the small boards. It follows item 12 because both change the negotiation loop (decision 21).

**Do.**
- **Measure first.** With the conflicts per pass that item 12 adds to the report, and per pass
  the nets re-routed and the expansions per search: on all 8 demos, which nets are still in
  conflict in the last five passes, where, and whether the same few nets trade the same cells.
  On pic_programmer, why the later passes still cost a third to a half of the first, when few
  nets should be left by then (how many are is not recorded: H6).
- Read item 24's list of where fastroute's pic_programmer routes differ from ours (no via
  against our 9). *(Item 24 finding, 2026-11-23: `8` of our `9` vias are `th_only`, led by
  `/CLOCK-RB6` with 3; `fastroute` puts 65% of copper on `bottom_layer` with `+24%` track length
  and switches layers at through-hole pads only; HyperRoute spends `93.2%` of its `5.31M`
  expansions oscillating across 17 negotiation passes, with only `46.7k` in `endgame` and `315.9k`
  in `cleanup` — see `bench/sweeps/2026-11-23_item24-differential-study/`.)*
- **Candidates, each run alone and recorded, each a hypothesis:**
  - the two from item 12: a two-phase schedule (present cost growing fast at first, then slowly
    while history grows faster, once conflicts stop falling); on a stall, history spread over the
    width a track claims round each conflict;
  - the order of the nets within a pass after the first: the nets in conflict longest first, by
    a fixed rule, against today's order by size;
  - handing the last few nets in conflict to the endgame once their number falls under a fixed
    count, measured as the outcome for each count. This is not "more iterations", which is ruled
    out; if it does not help, add it to that list.
  - **added 2026-11-21, evening, from [LITERATURE.md](LITERATURE.md); neither was taken up by
    any earlier revision, and neither is measured on this router:**
    - a history step that shrinks with the pass and is scaled by the conflict left ("Fifth
      round", the sub-gradient router; it might fail because its proof is for a problem with
      fixed capacities, which ours is not);
    - a soft margin one cell wider than the hard footprint while negotiating ("Second round",
      AutoRoute, its author's claim; it may cost completion on dense boards).
- Keep a candidate only if it holds on all 8 demos. A candidate that fails goes into
  `AGENTS.md`'s ruled-out list in the same pull request.

**Output.** Changes if a candidate is kept; baselines updated.

**Tests.** Per kept candidate, a synthetic board that shows the behaviour it fixes; determinism;
`copper_connected()` on every router test.

**Done when.** The per-pass record is in [PERFORMANCE.md](PERFORMANCE.md) for all 8 demos. Then
either a candidate is kept that at least halves pic_programmer's expansions (5,975,912 today, so
at most 2,987,956) with 125/125, with no demo routing fewer, 0 new DRC, and coldfire's and
video's expansions not higher; or each candidate is recorded as not kept, with its figures. The
0.54 s of fastroute is 8x and is not promised: say how far the kept result is from it.

### 29. The escape planner measured again on today's `main`

**Status:** done 2026-11-23

**PC qualification, PR #91.** At `9557422` the planner routed 2737/2835 demo connections against 2703/2835 by default, with zero new DRC violations. Vias rose from 1192 to 1648 (+38.3%). On KRT it routed 2901/4688 against 2916/4688. OrangeCrab exceeded its DRC ceiling (4 versus 0), as did ulx3s (26 versus 20). The two thread counts reproduced the scored sessions and work counts across all three interleaved rounds. The [manual planner gate](https://github.com/lfarrand/hyperroute/actions/runs/45247942555) passed on `main` at `07d9e03`. [pc/0008](../bench/history/pc/0008_2026-11-23_item-29-escape-planner_9557422.json) · [29-board PC evidence](../bench/sweeps/2026-11-23_item29-pc/README.md).

**Step C7 re-measurement on post-#112/#157 `main` (2026-12-14, PR #186, `c818e5cb`).** Re-measured on all 29 boards on Lee's PC under the Step M2 protocol with ordinary pages: [pc/0020](../bench/history/pc/0020_2026-12-14_step-c7-items-15-and-29-escape-planner-on-windows_3ee6f87.json), [krt-boards/0013](../bench/history/krt-boards/0013_2026-12-14_step-c7-items-15-and-29-escape-planner-on-krt-boards_3ee6f87.json), [Step C7 evidence](../bench/sweeps/2026-12-14_c7-escape-planner-29boards/README.md) and Step C8 per-pad map (`pad_map.json`). Passes `coldfire 534/534` (`+3`, `PLANNER_BASELINES` PASS) and confirms `orangecrab_ext_pll` and `ulx3s` historical DRC are now `0`, but fails the other 3 of 4 Step C9 default-promotion bars: `video` `2.60×` slower (`638.20 s` vs `245.51 s`, `2.83×` expansions, `video -2` routed), demo vias `+36.82%` (`1,791` vs `1,309`, `<= +15%` cap), and KRT regressions (`watchy` `7` new `copper_edge_clearance` DRC, `haasoscope_pro_max_test` `1,200 s` timeout). Stays opt-in; Step C8 uses `pad_map.json` to fix selective fine-pitch access.

**Why.** Finding H5. With `--escape-planner` the total was 2725/2875 in record 0007, the best
clean total recorded, but that was before items 1, 6 and 8, and item 15's via and time figures
date from then too. Item 15 waits for items 11 and 14; this measurement need not, and decision 4
(how many more vias Lee accepts) is easier to answer with today's figures.

**Do.**
- `tools/other_routers.py update`; if no other router has a new version, say so and reuse
  record 0013's comparison.
- Benchmark all 8 demos with `--escape-planner` and at default settings, alone on the machine,
  interleaved if the times are to be compared. Record it with `tools/bench_history.py record`.
  `tests/python/test_tools.py` compares `FULL_BASELINES` with the newest record at default
  settings: check that a record with the planner on does not count as one, and fix the test's
  reading if it does.
- Per board, on and off: routed, vias, track length, expansions and seconds per phase. For
  coldfire and video, where the extra vias are (escape vias a connection used, escape vias
  nothing used, others) and which phase holds video's extra time.
- Run the weekly planner gate by hand on `main` and give the run's link.
- **Since 2026-11-21:** its record is a benchmark record, so it is made on the PC and filed in
  the PC series item 35 opens (decision 24); the vias, routed counts and expansions may be
  counted on a cloud machine first.
- Write the table into [BENCHMARKS.md](BENCHMARKS.md), today's figures into item 15's **Why**
  and decision 4, and the planner's row into the gap table of section 1. No router change.

**Tests.** Tests for any tool change; otherwise none.

**Done when.** The record and the table exist, item 15 and decision 4 carry today's figures, and
the planner gate's run is linked; or what could not be run is recorded with the reason.

**Result so far (2026-11-22, `main` `a29d38c`, after items 9 and 10; checked again at `9ecbdb9`): the cloud counts are in. The PC timings below use `54edc04`; the PC archive from that date contains timings only.** Counted on a 2-core cloud
machine, which changes none of these figures; no time was taken there. Raw results, the phase
split, the via screen and the commands for the PC: [bench/sweeps/2026-11-22_item29-planner-retest](../bench/sweeps/2026-11-22_item29-planner-retest/README.md).

| board | KiCad routed, off | planner | new DRC, planner | vias, off | planner | expansions, off | planner |
|---|---:|---:|---:|---:|---:|---:|---:|
| the six smaller boards | 839/883 | 839/883, sessions identical | 0 | 188 | 188 | 75,221,253 | the same |
| coldfire | 516/534 | 532/534 | 0 | 297 | 416 | 192,474,031 | 287,853,392 (1.50x) |
| video | 1347/1458 | 1365/1458 | 0 | 707 | 1044 | 715,031,871 | 1,433,824,185 (2.01x) |
| all 8 | 2702/2875 | 2736/2875 | 0 | 1192 | 1648 (+38.3%) | 982,727,155 | 1,796,898,830 (1.83x) |

- The default run reproduces record `pc/0003` exactly on all 8 boards.
- **No board routes fewer with the planner and none gains a violation.** +16 on coldfire, +18 on
  video: the gain record 0007 showed (+15 and +19), and about its via cost (coldfire +40%, video
  +48%; then +49% and +43%).
- **On coldfire the planner used to save work and now costs it**: 0.81x the default's expansions
  before item 9 (236,854,861 against 293,620,764), 1.50x after. Item 9 cut the default run by a
  third and the planner run rose by 21.5%. Negotiation holds the whole increase (23 passes
  against 16). On video the planner doubles the expansions, as it doubled the time in record
  0007; negotiation holds 82% of the increase, at 2.7x the cost per pass.
- **Vias**: every unused escape is dropped, so the output holds 156 escape vias on coldfire and
  456 on video, more than the increase (the router's own vias fall by 37 and 119). A screen
  counts about 12 more vias on coldfire and 75 more on video that their net's tracks touch on
  one layer only: an upper bound on escape vias that carry nothing.
- **Determinism with the planner on** (2 threads twice, 1 thread once): all 8 boards pass.
- **Item 11 merged during the runs.** The merged router (`main` `9ecbdb9`) was run again on all
  8 boards both ways: the same sessions, expansions and searches, so the figures hold for it.
- **A screen beyond this item** (two boards, one run each, KiCad's DRC): `--escape-planner`
  together with item 11's `--global-route` gives coldfire 516/534 and video 1308/1458 with 0
  new DRC: the planner's gain is lost on coldfire and video routes 39 fewer than the default.
  The two options do not add up as they stand.
- **The gate's own checks pass here on `main` `a29d38c`** (`--baselines escape-planner`:
  541/542, 532 by KiCad, 287,853,392 expansions, exactly the baseline; and determinism on
  coldfire). `tests/python/test_tools.py` already tests that a record with the planner on is not
  read as one at default settings (`default_settings`, and a planner record filed in `pc/`): no
  tool change was needed.

**PC timing, gates and outstanding record**
- **The seconds, on Lee's PC: now measured (2026-11-22, `main` `54edc04`, three interleaved
  rounds, `--threads 32 --large-pages`).** video 286.16 s with the planner against 153.89 s
  without (1.86x the time), coldfire 62.60 s against 51.48 s (1.22x); the six smaller boards
  are within noise. Item 15's bar "video not slower than with the planner off" is not met.
  The archive contains all 48 sessions and router reports.
- **The benchmark record (2026-11-23):** the saved PC A/B run contains no KiCad scoring
  for those sessions. The scored planner rows came from the cloud run at `a29d38c`.
  The [PC record audit and commands](../bench/sweeps/2026-11-22_item29-planner-retest/PC_RECORD.md) describe the subsequent 29-board run filed above.
- **The planner gate's run on `main`: done.** Lee had it started on 2026-11-22 at 22:02 UTC:
  run [45075426554](https://github.com/lfarrand/hyperroute/actions/runs/45075426554) at `main`
  `54edc04`, job `coldfire-escape-planner`, success. (The run before it on `main` was
  [44917389070](https://github.com/lfarrand/hyperroute/actions/runs/44917389070) at `ad5cfd7`,
  before items 9 and 10.)
- **`tools/other_routers.py update` was not run**: no other router is compared here, and
  decision 28 holds them off the PC.
- The [PC phase times](../bench/sweeps/2026-11-22_item29-planner-retest/pc-phase-seconds.csv) cover all eight demos, both settings
  and all three rounds at `54edc04`. Video negotiation rose from 103.21 to 203.40 s
  (medians), accounting for most of its 132.27 s increase in median wall time.

### Phase H: added on 2026-11-21

These two are placed here only to keep the numbers; their place in the work is the order of work
in section 4. Both come from [LITERATURE.md](LITERATURE.md), "Third round", and both are
proposals: nothing in either was built or measured when it was written.

### 30. Integer (fixed-point) search costs, and the exact savings they allow

**Status:** done 2026-11-22

**Result (2026-11-22, PR #74 — not kept; added to `AGENTS.md`'s ruled-out list).** Measured on
Lee's PC (`AMD Ryzen 9 9950X3D2`, 16C/32T, Windows 11 Pro, PC in use) with Clang 23.1.6
(`-O3 -ffp-contract=off`), KiCad 10.0.8 and `--large-pages` against `main` `9ecbdb9`. Raw data:
[bench/profiles/2026-11-22_item30-search-costs](../bench/profiles/2026-11-22_item30-search-costs/README.md)
and
[bench/sweeps/2026-11-22_item30-integer-costs](../bench/sweeps/2026-11-22_item30-integer-costs/README.md);
full tables in [PERFORMANCE.md](PERFORMANCE.md).

- **Step 0 function profile (all 8 demos + synthetic `interf_u-rules`):** `open_list + via_walk`
  was `14.49%` on `coldfire` (`13.88% + 0.61%`), `19.79%` on `interf_u` (`18.47% + 1.32%`),
  `18.14%` on `video` (`17.30% + 0.84%`), `15.99%` on `pic_programmer`, `15.70%` on
  `complex_hierarchy`, `15.33%` on `multichannel_mixer`, `11.16%` on `StickHub`, `11.36%` in-exe
  (`4.45%` total) on `ecc83-pp`, and `21.39%` on synthetic `interf_u-rules`. Both exact savings
  cited in **Why** were already mostly absorbed before item 30: item 9 replaced `search_window`'s
  `1e-4f` stale check with the 1-bit `kFlagExpanded` flag, and `#56` added `NodeRec::since_via`,
  cutting `recent_via_near` from ~10% down to `0.00%–1.32%`. Because 5 of 8 demos were >= 15%,
  the Step 0 stop rule did not fire and Steps 1 and 2 were implemented and measured.
- **Step 1 (`128/181` fixed-point `uint32_t`, `-0.011%` diagonal error, `uint16_t hist_` at `1/16`,
  `pres_` at `1/256` capped at `65536`, 64×64→128-bit multiply, exact integer `CoarseHeuristic` /
  `FineBackwardHeuristic` / `corridor_search`, `RadixHeap`):** 3-round interleaved PC A/B across
  all 8 demos failed every gate clause:
  - Routed fewer on 4 of 8 demos (router-reported connections on the identical DSNs: `interf_u`
    198 -> 193, `StickHub` 231 -> 228, `coldfire` 525 -> 523, `video` 1360 -> 1356; -14 connections
    total; a 1-round screen of coarser `32/45` + `1/16` pres also lost -6 on `interf_u`, -3 on
    `StickHub`, -1 on `video` and blew `video` from 15 to 24 passes, `+44.7%` expansions).
  - More negotiation passes on `complex_hierarchy` (9 -> 10) and `multichannel_mixer` (10 -> 11);
    expansions outside ±5% on 7 of 8 demos.
  - Failed the >= 15% lower time/expansion bar on both `interf_u` (`184.9 -> 172.9 ns/exp`, -6.5%,
    not resolved) and `coldfire` (`281.2 -> 246.4 ns/exp`, -12.4%, not resolved; quiet Round 2
    `251.7 -> 245.8`, -2.3%), and was +2.3% slower on `video` (`202.0 -> 206.6 ns/exp`).
- **Step 2 (each alone, byte-identical to Step 1 on all 8 demos):**
  - `FRadixHeap` (32-bucket `f`-only radix heap, 768 B L1-resident + 4-byte `QuadHeap32` for
    `f == cur_f`): byte-identical on all 8 demos; vs Step 1 `int-radix`, `interf_u` -1.4%
    (`170.5 ns/exp`), `coldfire` +2.0% (`251.4 ns/exp`), `video` +2.4% (`211.5 ns/exp`) — not
    resolved / slower on the two largest boards.
  - `DialRadixHeap<4096>` (exact circular bucket queue, 4-byte node slots, 2-level `tzcnt` bitset,
    overflow `RadixHeap`): byte-identical on all 8 demos; slower than `RadixHeap` on 8/8 demos
    (`+0.6%` to `+5.8%`). A 4-board screen of `DialRadixHeap<512>` was `+1.5%` to `+10%` slower.
  - Re-profiling `s7_fradix` on `interf_u` (`open_list` `18.47% -> 17.23%`, `via_walk` `1.32% ->
    1.20%`) confirmed that the A* inner loop on Zen 5 is cache-latency and
    memory-bandwidth bound (`nodes[nb]`, `sites[c]`, `via_check`), not floating-point ALU bound.
- **Larger-board caveat (`AGENTS.md`):** On boards near the 60M-cell cap, shrinking `hist_` from
  `float` to `uint16_t` saves 120 MB without widening `NodeRec` (16 B), though it did not yield a
  15% per-expansion speedup on today's demos. Revisiting fixed-point search costs would require a
  larger-board profile showing `open_list` + FP ALU above ~25% of active CPU and a negotiation
  cost schedule that preserves completion under exact integer tie-breaking. Router code, golden
  hashes and gate baselines on `main` are unchanged.

**Why.** Search costs are `float` (`g` in the search record, `hist_` and `pres_` in
`src/router_internal.hpp`), and a stale heap entry is told apart with a tolerance of `1e-4`
(`src/router_search.cpp`). Item 8's result names two exact savings that the rounding blocks: a
heap without stale entries (the open list was about a quarter of the A* loop) and a cache of via
ancestors (the parent-chain walk was about 10%). LITERATURE.md has a bucket queue credited by
pcb-routing's author with 30% less processor time, and a bucket heap for small integer costs;
both were set aside because they change the pop order. With costs as scaled integers, ties and
re-parenting are exact, a bucket queue is an exact priority queue, and the result rests on no
platform's floating point. **This is our inference. No source claims it for a router like ours
and no run supports it.** It lowers the cost of an expansion, not their number, so it is worth
less than item 9 and follows it (decision 25).

**Do.**
- **Measure first, and stop if the ceiling is too low.** On `main` after item 9, profile by
  function: the open list's share and the parent-chain walk's share of the route time. Item 8's
  shares predate items 9 and 23 and may have moved. A profile of interf_u, coldfire and one
  board with classes is a screen, to see whether the item is worth starting; it rules nothing
  out (`AGENTS.md`: a possible speed improvement is tested on all 8 demos). To stop the item,
  profile all 8 demos and give each board's two shares: only if the two together are under 15%
  of the route time on every one of them, record the profiles, mark the item not kept, and add
  it to `AGENTS.md`'s ruled-out list with the figures of all 8.
- **Choose the unit and prove the bound.** One fine-grid step is a fixed integer (a power of
  two); the diagonal step a fixed integer ratio to it, used by the edge cost and the heuristic
  alike so that the heuristic stays consistent; via, corner and class costs in the same unit.
  State the largest path cost a board at the grid-size cap can reach and show that it fits the
  integer type with room, as a test.
- **Quantise the congestion costs.** History and present-congestion costs are real multipliers
  today. Give each a fixed-point form and show, per pass on all 8 demos, the conflicts left
  beside today's. This is the step most likely to fail: a coarser cost can change how
  negotiation converges.
- **Step 1, the one change of output.** Integer costs with today's radix heap. Develop behind a
  build option; when it lands the option goes and `main` has one cost type. New gate baselines,
  new golden hashes, one benchmark record.
- **Step 2, each alone, each with output identical to step 1.** The stale tolerance removed; the
  via-ancestor cache; a bucket queue in place of the radix heap if the range of keys allows.
  Keep each only if it is identical and measurably faster; record the others with their figures.
- Speed is measured on Lee's PC (decision 24; `AGENTS.md`, "Speed is measured on Lee's PC").
  Expansions and routed counts are compared on any machine.

**Output.** Changes once, in step 1. Every baseline and golden hash moves once.

**Tests.** The cost bound; each quantised cost against its real value within the unit; the
heuristic is consistent on a grid with every cost class; determinism at 1 and N threads; the
golden boards on the three `build-test` jobs; `copper_connected()` on every router test.

**Done when.** Either: on all 8 demos no board routes fewer, there is no new DRC violation, no
board takes more negotiation passes, total expansions are within 5% of the result before step 1,
and the time per expansion is at least 15% lower on interf_u and on coldfire (decision 25), with
each step 2 change recorded as kept or not. Or: the item is recorded as not kept, with the
profile or the failing step's figures, and added to the ruled-out list.

### 31. Multilevel routing above a size threshold

**Status:** done 2026-12-15

**Closed 2026-12-15 (Steps S14 & S15, PR #205 — NO-GO on 3rd coarse level, `N` left unset):** 21 timed runs on Lee's Ryzen 9 9950X3D2 (`--pin-main-cpu 20`, ordinary pages) across `1×–16×` synthetic tiled `video` (`1,458–23,328` connections) passed **`0` new KiCad 10.0.8 DRC across `17/17` checked boards** and verified the Cong et al. (ICCAD 2001), MARS (ICCAD 2002 / TCAD 2005), and MR (Lin & Chang ICCAD 2002 / TCAD 2004; Ho et al. ICCAD 2003) multilevel sources in [LITERATURE.md](LITERATURE.md):
- **Coarse global share > 20%:** **NO** — `0.247%–0.771%` (`--global-route`) and `0.664%–1.371%` (`--wide-batch --global-route`), peaking at **`1.371%`** (`9.40 s / 685.48 s`, `2,361,248` coarse nodes, `99.64%` corridor hit rate) on `video-16x`.
- **Peak memory > 126 GiB:** **NO** — max **`10.64 GiB` Peak WS / `11.21 GiB` Peak PF** (`8.9%` of `126 GiB`; `--global-route` stays `<= 7.77 GiB` PF through `16×`).
- **`max_cells` (`60M`) coarsens fine grid:** **YES** — pad-pitch alignment rejected at `video-4x` (`90.71 -> 102.50 µm`, `51.53M` cells) and explicit coarsening fires at `video-8x` (`135.89 µm`, `58.86M` cells) and `video-16x` (`192.28 µm`, `58.91M` cells). Because that is a fine-grid representation cap rather than a coarse-graph scaling limit, a third coarse level does not address it; **Step S15 closes NO-GO with `N` left unset**, unblocking items **81 (`MC9`)** and **83 (`GPU1`)**.
- **3-round M2 A/B on `video-2x` (`--wide-batch --global-route` vs `--wide-batch`):** resolved **`1.492×` faster** (`249.85 -> 167.45 s`, `-32.98%` median, `3/3` wins, `-45.66%` exp) at `-45` routed (`2,745` vs `2,790/2,916`).
- **Phase P census on `video-16x`:** serial `endgame + second_chance` takes **`60.8%–70.6%`** of router time and the `2 GiB` scratch heuristic caps workers `16 -> 7` despite `701 MiB` paged slabs (`53K–81K` `slab_frees`), while pass-1 concurrency hits `2,968` (`8×`) and `5,936` (`16×`) — prioritizing item **81 (`MC9`)** ahead of item **83 (`GPU1`)**.

**Added 2026-11-29** ([LITERATURE.md, "TraceMaker, read as a source"](LITERATURE.md#tracemaker-read-as-a-source-2026-11-29)). If the per-thread node arrays limit memory on a board above the threshold, try allocating the search state by pages, counted by pages touched. Measure the peak memory first.

**Input preparation (2026-11-23, roadmap step 34).** The pinned local generator and
the four synthetic input counts are in [BENCHMARKS.md](BENCHMARKS.md#synthetic-tiled-video-inputs-item-31).
Only the inputs have been prepared. Routing and measurement wait for the global-guidance
outcome at roadmap step 7 (item 11) and the ordering after step 30. `N` remains unset.

**Why.** Lee, 2026-11-21: larger boards will be routed than the demos, so multilevel routing is
not to be ruled out because today's boards are small; it is to be tried by a decision of the form
"if connections > N" (decision 26). The largest demo has 1,458 connections. Item 11 gives two
levels: a coarse graph with capacities, then the fine grid. Multilevel routing adds levels above
that: cells merged into larger cells level by level, the smallest problem solved at the top, the
result refined on the way down with rip-up where a level is congested. **That account is from an
unverified note** (`research/notes-2026-11-20-search-and-partitioning/2-hierarchical-routing.txt`),
which names Cong and others, Lin and Chang, and MARS; none was read, and the note's "very high"
reduction and "excellent" quality are its own words. One fact of ours bears on large boards
already: the grid is capped (`max_cells`, 60 million cells over all layers, in
`include/kr/router.hpp`) and coarsened to fit, so a board large enough loses resolution before
it loses time.

**Do.**
- **With item 11, not after it:** item 11's coarse stage is built so that it can be applied to
  its own output, and reports its node count and time per board (the bullet added to item 11).
- **A corpus of large boards.** A tool that tiles a demo into one board of 2, 4, 8 and 16 times
  its connections, with nets joined across the tiles so that it is not several small problems
  side by side. Label it synthetic, in a series of its own, pinned as item 25's stand-in is.
  Add item 5's boards when they exist; a tiled demo is not evidence about a real large board.
- **Read the sources in full** and write them into LITERATURE.md: what each scheme coarsens,
  what it routes on the way up, and what it reports on boards as opposed to chips.
- **Find where two levels stop being enough.** With item 11 on, per board of the corpus:
  connections, fine cells, whether the cap coarsened the grid, coarse nodes, the coarse stage's
  share of the route time, peak memory, routed and expansions. Name the smallest board at which
  the coarse stage is more than 20% of the route time, or the cap coarsens the grid, or memory
  passes what the PC has. **If no board up to 16 times video shows any of the three, record
  that, leave `N` unset, and end the item:** two levels are enough at the sizes tried.
- **Otherwise build the third level** as item 11's stage applied to its own output, with item
  11's fallback at every level (a level's answer may have no realisation one level down).
  `--multilevel auto|on|off`, default `auto`:
  - `auto` uses the third level only when the board has more than `N` connections, `N` chosen
    from the data. That is the whole trigger, as decision 26 has it. If the data shows that the
    coarse node count predicts better (a large sparse board and a small dense one can have the
    same number of connections), it may be added only as a second condition that must also
    hold: it can keep a board above `N` on two levels, and it can never send a board at or
    below `N` to the third;
  - `off` never uses it, at any size;
  - `on` uses it at any size, the threshold ignored. It is for tests and for measuring a board
    under the threshold, and it may change that board's output.
- With `auto` (the default) or `off`, a board at or below the threshold gets output
  byte-identical to the router without the option: the gate's golden hashes do not move. The
  guarantee does not cover `on`.

**Output.** No change below the threshold. Above it, changes, on boards no gate holds today: add
the smallest tiled board that crosses the threshold to the weekly gate.

**Tests.** The tiling tool; the threshold decision at, below and above `N` for each of `auto`,
`on` and `off`; if a coarse-node-count condition is added, a board at or below `N` with a large
coarse graph stays on two levels under `auto`; a board where the third level's corridor fails and
the fallback routes it; determinism at 1 and N threads above the threshold; `copper_connected()`
on every router test.

**Done when.** Either: the corpus and its table exist, the sources are read, `N` is chosen from
the table, the 8 demos and every board under `N` are byte-identical, and on the largest board of
the corpus the route time is at least 25% lower than with two levels, with no fewer routed and
no new DRC violation. Or: the table shows that two levels are enough at every size tried, or the
third level did not help, and that is recorded with its figures and `N` left unset.
### Phase I: added on 2026-11-21, from the fourth literature round

Three items: two of measurement (32 and 33) and one small item of source work (34). Their
place in the work is the order of work in section 4. All three come from
[LITERATURE.md](LITERATURE.md), "Fourth round". One part was built and counted on this router
the day they were written: count 1 of item 33, in pull request #50. Nothing else in the three
was built or measured on this router when they were written (counts 2 and 3 of item 33, and all
of items 32 and 34).

### 32. Two build experiments on the PC that change no route: allocator, profile-guided build

**Status:** done 2026-12-15

**Closed 2026-12-15 (Step M4 — Lee closeout):** Lee closed item 32 with the PR #69 results recorded below (`mimalloc`, LTO, PGO, and MSVC vs Clang baseline measured and not kept as defaults), waiving the remaining `clang-cl` ISA and `#42` `norm()` 29-board repeat sweeps.

**Taken on 2026-11-22**, third of Lee's queue (34, 10, 32, 24, 14, 16), from `main` `ea758fa` (after item 10 merged as #66). The two experiments first; the four re-measurements follow.

**Result of the two experiments (pull request #69, 2026-11-22). Neither is kept as a default; the
item stays in progress for the four re-measurements.** Lee's PC, 32 threads, the 8 demos,
interleaved rounds, the PC in use; every session and expansion count identical across every
build below (222 runs), so no build changes a route.
- **Allocator: not kept.** mimalloc 3.7.0 for the program's `operator new` and `delete`
  (`-DKR_MIMALLOC=ON`): no board faster, video slower (153.6 to 156.3 s, 0.98x, resolved by the
  tool's rule), the other seven not resolved. As expected: the search does not allocate, and the
  grid's arrays go to the operating system directly (item 34). The option stays in the build
  files, off, so the result can be repeated.
- **Link-time optimisation alone (`-DKR_LTO=ON`): no gain.** Not resolved on any board (sum of
  medians 216.5 s against 217.5 s).
- **Profile-guided build with link-time optimisation (`-DKR_PGO=GENERATE`, then `USE`; trained on
  pic_programmer, StickHub and interf_u): a small gain on the large boards, not kept as a
  default.** Three rounds: video 153.6 to 151.3 s (1.01x, resolved), the rest not resolved. Five
  rounds on the three largest: coldfire 51.1 to 48.6 s (1.05x, resolved), interf_u 9.43 to
  8.77 s (1.07x, not resolved), video 149.2 to 147.4 s (1.01x, not resolved). Coldfire and video
  were not training boards. Read as: about 1% to 5%, real on coldfire, at the cost of a
  two-stage build whose profile must be kept fresh. It is a candidate for release binaries, a
  decision for Lee; nothing in CI builds with it.
- **MSVC (19.52) against Clang (23.1.6), and MSVC's own `/LTCG` and profile-guided build:
  nothing resolved either way** except multichannel_mixer (MSVC 0.97x, slower), on a PC busier
  than in the first run (sums of medians 242.2 s Clang, 241.0 s MSVC, 239.2 s `/LTCG`, 236.6 s
  MSVC profile-guided). **Sessions are identical across the two compilers and all their
  variants**, which the golden hashes say they should be; that is now measured on the 8 demos.
  This is the "clang-cl against MSVC" re-measurement at the default instruction set, done early.
- **Not run:** a quiet PC; more training boards or the large boards as training; the three
  remaining re-measurements (instruction sets, the hoisting patch, the gain of #42's `norm()`).
- Raw runs and the scripts: [bench/sweeps/2026-11-22_item32-build-experiments](../bench/sweeps/2026-11-22_item32-build-experiments/README.md).

**Why.** The fourth literature round left two changes that touch the build and not the
algorithm, each with a figure from another program and none from ours: fastroute's developer
measured 7 to 9% from the mimalloc allocator and keeps a profile-guided build. Against them:
jemalloc on Linux showed nothing here, and the A* loop does not allocate. Each is cheap to try
and each is required to leave the session byte for byte, which is checked, not assumed; then
the only question is the time, which is measured on Lee's PC. (Large pages, the third change
of that round, needs source code and is item 34.)

**Do.**
- One experiment at a time, each against the same commit of `main`, on all 8 demos, by the
  protocol of item 27 and of `AGENTS.md`: at least three runs per variant, interleaved, the
  median and the range, the machine's use noted. Compare every variant's session with the
  base build's, apart from the lines that hold file names: a variant whose session differs is
  out, whatever its time.
- **Allocator.** Link mimalloc in place of the default allocator (a build option, not a
  dependency of the default build). Record what was installed on the PC and where.
- **Profile-guided build with link-time code generation** (MSVC `/GL`, `/LTCG`, `/GENPROFILE`
  then `/USEPROFILE`; the clang-cl counterpart if clang-cl is installed). Train on three demos
  and measure on all eight, and say which were the training boards. The floating-point
  settings stay as they are (`/fp:precise`, no contraction).
- Write each result into [PERFORMANCE.md](PERFORMANCE.md) with the raw runs under
  `bench/sweeps/`. A gain inside the range of the runs is "not resolved", not "no gain".
- **Added 2026-11-21, evening: four re-measurements Lee asked for on the PC, which were in no
  item** (finding J3). They are of this item's kind: the build or the commit changes, the routes
  must not, and the answer is a time on the PC. Each on all 8 demos, with item 35's harness,
  after the two experiments above or beside them. The cloud figures they replace are screens
  ([PERFORMANCE.md](PERFORMANCE.md), "Micro-optimisation A/B").
  - **Instruction sets.** MSVC's default (SSE2) against `/arch:AVX2`, `/arch:AVX512`, and
    `/arch:AVX512` with `/vlen=256`. Expectation, not a result: small, since the vectoriser
    finds almost nothing in the hot files. Not in this test: allowing FMA contraction, which
    changes rounding and so is a change of output, not a flag.
  - **clang-cl against MSVC**, at the default and with the same instruction sets, and with
    `-march=znver5` if the installed Clang knows it (not checked). Record what was installed.
  - **The hoisting patch** (`bench/sweeps/2026-11-20_micro-ab/hoist.patch`: the A* loop's
    unchanging reads copied into locals). On the cloud machine it was 3 to 4% on interf_u in
    every round and nothing on the larger grids.
  - **The gain of #42's `norm()` change:** the commit before `ccb96d9` against it, on all 8
    demos and on the synthetic StickHub-rules-sealed (labelled synthetic), where the cloud
    machine showed 1.38x to 1.52x.
  A variant whose session differs from the base build's is out, whatever its time; for a
  compiler or an instruction set that is a finding to record, since the golden hashes say the
  session should not depend on either.

**Tests.** The build options are covered by building with them in one CI job each, if they are
kept.

**Done when.** Each of the two has, on all 8 demos, a median and a range against the base
build and an identical session; and for each the plan says kept (with the option's name and
the default it was given) or not kept, with the figures. What could not be run is recorded
with the reason. **Since 2026-11-21, evening:** the same for each of the four re-measurements,
with the verdict "a gain", "no gain" or "not resolved" naming all 8 boards. The item may land
in more than one pull request, the two experiments first.

### 33. Three counts: legality tests a cost test would skip, failures from the target's end, pin order

**Status:** done 2026-11-22

**Why.** Three ideas of the fourth literature round can each be judged by a count before
anything is built, and a count is the same on any machine.
- **A cost test before the legality tests.** The A* loop tests a neighbour's legality before it
  asks whether the neighbour is already reached at no greater cost. Asking first, with a lower
  bound that needs no occupancy, rejects only neighbours the loop would reject later (not all
  of them: one that is rejected only because of the congestion on it is not seen by the
  bound), so the routes cannot change. What it saves is the legality tests of the neighbours
  it does reject, which on a wide or high-clearance class are the disk loops and exact checks
  of item 10. The count is of exactly those.
- **Failures found from the target's end.** Most of the costliest searches fail after flooding
  their window. Dion's router of 1988 spread a wavefront from both ends because the boxed-in
  end is usually the cheap one to exhaust.
- **Pin order.** The same router's run time changed 25 times with the order in which a net's
  pins were chained. We order by Prim.

**Do.**
- **Count 1.** A counter, off by default, of the legality tests the loop runs by kind (cell,
  disk, exact, cached edge) and of those a cost test first would skip, with a check that no
  neighbour it would skip is then accepted. Run it on all 8 demos and on the synthetic rule
  boards, and report per board the share skippable of each kind, weighted by what each kind
  costs if the profile of item 10 gives that.
- **Count 2.** For each failed search, the number of cells reachable from its target inside
  the same window under the same legality, beside the expansions the search spent. A reverse
  flood with no cost, for counting only. Report, per board, how many failures would have
  ended within 1,000, 10,000 and 100,000 cells from the target's end, and what share of all
  expansions those failures hold.
- **Count 3.** Total expansions and routed connections on all 8 demos with the net's pads
  joined in two other deterministic orders than Prim's nearest-first (farthest-first, and the
  order of the DSN), behind a test-only option. This one changes routes: it is a measurement
  of sensitivity, not a candidate default, and its sessions are not compared.
- For each count, one line in [PERFORMANCE.md](PERFORMANCE.md) with the table, and a verdict
  here: build it (as a step of which item) or not, with the figure that decided.

**Count 1 is counted (2026-11-21, pull request #50). Verdict: build it, as a step of this
item.** On all 8 demos and the two synthetic rule boards, 72.7 to 76.9% of the legality tests
the loop ran were on a neighbour a cost test first would have rejected, no kind on any board
under 71%, and in 12.3 billion tests no such neighbour was then accepted. The table is in
[PERFORMANCE.md](PERFORMANCE.md), "Legality tests a cost test placed first would skip".
- What decided: about three quarters of the tests, on every board and of every kind, and a
  rule that held without exception. The change is a few lines of `src/router_search.cpp` (the
  search lane's file, so it is this item's and not item 10's, whose cost it bears on) and
  keeps every session byte for byte.
- What the verdict does not say: what it is worth in time. The count is of tests, not of their
  cost. Once the test is moved, the time is measured on the PC, on all 8 demos, by the
  protocol of `AGENTS.md`; until then no gain is claimed.
- Its tests when built: every session and every expansion count identical to `main`'s on all 8
  demos and the synthetic rule boards, and `skippable_relaxed` still 0 with the counter on.
- **Count 1 built and measured on Lee's PC (2026-11-21, pull request #56):** cost-first pruning is
  now active for both track neighbours and via moves (`src/router_search.cpp`), alongside compact
  16 B `NodeRec` / 8 B `SiteRec`, an exact O(1) `since_via` guard for `recent_via_near`, an O(1)
  `RadixHeap` non-empty bitmask (`src/astar_heap.hpp`), and per-item `need` AABB rejection + early
  exit in `exact_ok` / `SpatialIndex::query`. Measured interleaved on Lee's PC (9950X3D2, Clang
  23.1.6, 3 rounds, all 8 demos, PC in use): clear gain (non-overlapping ranges) on all 8 boards
  — `StickHub` 3.34x, `complex_hierarchy` 2.27x, `coldfire` 1.97x (134.32 s -> 68.02 s),
  `pic_programmer` 1.79x, `ecc83-pp` 1.58x, `multichannel` 1.48x, `interf_u` 1.41x, `video` 1.26x
  (370.24 s -> 294.85 s); sum of medians 532.10 s -> 378.63 s (1.41x), with byte-identical `.ses`
  and identical expansions on all 8 demos ([PERFORMANCE.md](PERFORMANCE.md);
  [bench/sweeps/2026-11-21_astar-hot-path-ab/](../bench/sweeps/2026-11-21_astar-hot-path-ab/README.md)).
- **Count 2 is counted (2026-11-22, pull request #68). Verdict: do not build a separate target-end
  failure probe.** `--count-target-failures` runs a cost-free reverse BFS from `marked_goals`
  inside the same window (capped at 100,001 cells; checks static obstacles, hard occupancy,
  corridors, `forbid`, own vias, and BFS-tree same-path via spacing) and reports cumulative
  buckets (`work.target_failures`). On all 8 demos (`main` `354b529`, after item 9), sessions are
  8/8 byte-identical, expansions equal, off is all zero, and 1 vs 4 threads give identical counts.
  Deciding figures: item 9's post-negotiation backward A* already cut total failed expansions on
  the two large boards from 27.15% to **0.98%** (`coldfire`: 0.40% at `<=1k`, 0.54% at `<=10k`,
  0.78% at `<=100k`) and from 27.19% to **2.91%** (`video`: 1.14% at `<=1k`, 1.69% at `<=10k`,
  2.00% at `<=100k`); because even the total of all failed searches across all buckets is under 3%
  on both big boards, the single-visit BFS approximation cannot overturn the verdict. On
  `interf_u` alone, small-target failures still hold 13.83% (`<=10k`) to 23.37% (`<=100k`) of its
  own 57.2M expansions (13.36M, ~1.4% of the 8-demo expansion sum, ~2.8 s on the PC) in
  repair/second-chance/cleanup searches below or near item 9's fine backward trigger — worth
  noting for `interf_u` if its repair time is ever targeted, but too small on the 8-demo sum for
  a separate reverse-BFS probe. Table in [PERFORMANCE.md](PERFORMANCE.md); raw data in
  [bench/sweeps/2026-11-22_item33-counts-2-and-3/](../bench/sweeps/2026-11-22_item33-counts-2-and-3/README.md).
- **Count 3 is counted (2026-11-22, pull request #68). Verdict: keep Prim; do not build another
  pin-chaining order.** `--pin-order prim|farthest|dsn` tested all 8 demos with KiCad 10.0.8 DRC
  (0 new DRC across all 24 runs). Deciding figures: total expansions rise from 982.7M (`prim`,
  2702/2875 routed) to 1,258.3M (`dsn`, **1.28x**, 2676/2875 routed, -26 connections, worse on 7/8
  boards) and 1,822.1M (`farthest`, **1.85x**, 2641/2875 routed, -61 connections, worse on 8/8
  boards; `video` drops 1347 -> 1290 at 2.04x expansions and 1,114 vs 707 vias). Sensitivity is
  real, and Prim already beats both alternatives decisively in expansions and completion. Table in
  [PERFORMANCE.md](PERFORMANCE.md); raw data in
  [bench/sweeps/2026-11-22_item33-counts-2-and-3/](../bench/sweeps/2026-11-22_item33-counts-2-and-3/README.md).

**Tests.** Each counter is equal at 1 and at 4 threads, leaves the session identical when
switched on (counts 1 and 2), and is zero when off. Count 1's check that nothing skippable is
accepted is asserted to be zero in a test.

**Done when.** The three tables exist for all 8 demos; counts 1 and 2 are shown to change no
session; and each idea has its verdict in this section. If a count cannot be made as described,
what was counted in its place is said.

### 34. Large pages for the grid's arrays

**Status:** done 2026-11-22

**Taken on 2026-11-22**, first of Lee's queue (34, 10, 32, 24, 14, 16). **Result (pull request
#64 for the code, merged as `0f5a64a`; the measurement in the pull request after it): kept. The option is `--large-pages` (`RouterOptions::large_pages`), and its default is
off.** On Lee's PC, all 8 demos at 32 threads, three interleaved rounds against a build of
`main` `2e0fb79`, the PC in use, the pages obtained in all 24 runs with the option and every
session identical: video 205.76 s [200.84..206.59] to 192.04 s [191.21..193.49], 1.07x;
coldfire 60.79 [60.27..62.64] to 57.87 [57.20..58.19], 1.05x; multichannel_mixer 1.02
[0.97..1.02] to 0.93 [0.89..0.96], 1.10x; the other five not resolved; the sum of the medians
279.4 s to 262.6 s, 1.06x. The figures are in
[bench/sweeps/2026-11-22_item34-large-pages](../bench/sweeps/2026-11-22_item34-large-pages/README.md).
- **What is built.** One allocator for the arrays the search reads at random
  (`src/page_alloc.hpp`): per thread the node and site records, and the static word, edge cache,
  occupancy counts and their 2D maps, history, stamp marks and barred-cell marks. Windows:
  `VirtualAlloc` with `MEM_LARGE_PAGES` after enabling the privilege. Linux: `madvise` with
  `MADV_HUGEPAGE`, and `AnonHugePages` read back per array. A refused block falls back. The
  report's `large_pages` says per array what was obtained, and a note on standard error says it
  for the run.
- **The right on Lee's account** was already held (`whoami /priv`), so nothing was changed on
  the PC; Lee also gave leave to enable it (2026-11-22).
- **Why the default stays off.** The brief says so, and nothing measured argues the other way
  yet: every request on the PC was granted at once, so what a refusal or a slow grant costs on
  a machine short of contiguous memory was not seen; and large pages on Windows cannot be paged
  out (2.5 GB on video). **Decided by Lee, 2026-11-22:** the PC's benchmark records (`pc/NNNN`) are taken with
  the option from now on (`docs/BENCHMARKS.md`).
- **Open after this item.** In the 8-demo run the build with the option off was 1.6% slower
  than `main` on video, resolved by the tool's rule; a second run of those two builds alone,
  five rounds, did not find it again (video 207.54 s against 209.17 s, not resolved; the bench
  page's section 2). A cost of at most about 1% with the option off is neither shown nor ruled
  out. One thread count was measured (32).
- **For item 10:** new per-node or per-class maps go through the same allocator
  (`paged<T>("name")` in `src/router_internal.hpp`), so that they are in the report and get
  large pages with the rest.

**Read first (2026-11-21, pull request #58).** The grid's arrays changed: `static_cell_` (4 bytes a node) replaces four maps, `stamp_mark_` (1 byte a node) replaces two 4-byte stamp generations, and `site_occ_`, `site_m_nz_` and the block counts are new (per site). The node record is 16 bytes since #56. The allocator this item adds covers the arrays as they are now.

**Why.** Huge pages gave this router 1.14x on coldfire on the Linux VM with no code change
(pull request #44: a glibc setting, two interleaved runs each; video 1.14x on one run each),
and the gain grew with the memory the board holds. Windows has no automatic large pages: the
program must ask for them. Two game engines that live on random access to large tables report
5 to 10%, and up to 30%, from large pages on Windows ([LITERATURE.md](LITERATURE.md), "Fourth
round"). There is no figure for this router on Windows at all. This is source work on the grid
lane's ground, so it is an item of its own and not part of item 32.

**Do.**
- Allocate the grid's large arrays through one allocator with an option for large pages, off
  by default, falling back to the ordinary allocation when the request fails.
- **Windows:** `VirtualAlloc` with `MEM_LARGE_PAGES`, the size a multiple of
  `GetLargePageMinimum`, after enabling `SeLockMemoryPrivilege` in the token. That either gives
  large pages or does not, and the report says which, per array.
- **Linux:** `madvise` with `MADV_HUGEPAGE` is only advice to the kernel's transparent huge
  pages and guarantees nothing, so it is not the same option under another name: report how
  much of the arrays the kernel in fact backed with huge pages (`AnonHugePages` in
  `/proc/self/smaps`), and record a run that got none as such, not as a result.
- The "Lock pages in memory" right on Lee's account is his to grant: ask him before the first
  run on the PC. A request can also fail on a machine that has been up for long; say in each
  run's record whether the pages were obtained.
- Measure on the PC on all 8 demos by the protocol of item 27 and of `AGENTS.md` (at least
  three runs per variant, interleaved, the median and the range), with every session compared
  with the base build's. Taken when item 10 is not in progress in the same files. **Since
  2026-11-21, evening, it goes ahead of item 10** (section 4), and uses item 35's harness.

**Tests.** The allocation falls back when large pages are refused (a unit test that forces the
refusal); the session is identical with the option on and off; the report's field says what
was obtained.

**Done when.** On all 8 demos there is a median and a range with large pages obtained against
the base build, and identical sessions; and the plan says kept (with the option's name and
its default) or not kept, with the figures. If the right could not be had or the pages could
not be obtained, that is recorded and the item waits.

### Phase J: added on 2026-11-21, evening, by the handover

One item. It is what every timing and every change of output waits for (findings J1 to J4), and
it was in no item. Nothing in it is built.

### 35. The first benchmark record on the PC, and the tools to measure there

**Status:** done 2026-11-21

**Result (2026-11-21).** Implemented on Lee's PC (`AMD Ryzen 9 9950X3D2 16-Core Processor`, 16
cores / 32 threads, 126 GB RAM, Windows 11 Pro, Clang 23.1.6 `-O3 -ffp-contract=off`, KiCad
10.0.8) against `main` at `0acc613`:

- **Harness (`tools/ab_bench.py`):** cross-platform stdlib-only interleaved A/B and thread-sweep
  harness for Windows, Linux and macOS. Runs one router process at a time, rotates variant order
  each round, records wall time and the child process's CPU time (`GetProcessTimes` on Windows,
  `RUSAGE_CHILDREN` delta on POSIX), preserves exit code 2 as a valid incomplete route while
  flagging other failures/timeouts, hashes `.ses` output ignoring only `(session ...)` and
  `(base_design ...)` filename lines, and reports median, `[min..max]`, speedup ratio and
  `faster`/`slower`/`not resolved` verdicts per board. A verdict of faster or slower needs three
  good runs of both variants; `--require-identical` makes differing sessions or expansions fail the
  run, and a variant that differs between its own runs is named. Covered by unit tests in
  `tests/python/test_tools.py`, the Windows half with the system's calls stood in for as well as on
  the Windows job.
- **PC series filing (decision 29):** `tools/bench_history.py` adds `--series pc` (writing to
  `bench/history/pc/`), `--compiler`, Windows processor lookup via `winreg`, and dedicated `(pc)`
  summary tables in `docs/BENCHMARK_HISTORY.md` that never mix PC and cloud VM seconds.
  `tools/ci_regression.py` adds `baseline_record()`, which follows the newest default-settings
  8-demo record in `bench/history/pc/` once present; `tests/python/test_tools.py` enforces it.
- **First PC record (`bench/history/pc/0001_2026-11-21_first-pc-record-plan-item-35-post-58_0acc613.json`):**
  all 8 KiCad 10.0.8 demos at default settings (all 32 threads, HyperRoute only per decision 28):
  **2698/2875 routed (93.8%), 0 new DRC violations, 268.0 s total** (`ecc83-pp` 0.06 s,
  `complex_hierarchy` 0.35 s, `multichannel_mixer-unrouted` 1.12 s, `pic_programmer` 1.27 s,
  `StickHub` 1.94 s, `interf_u` 8.28 s, `kit-dev-coldfire-xilinx_5213` 58.27 s, `video`
  196.67 s). Matches cloud record `0015` identically on all 8 demos for routed connections, vias,
  track_mm, expansions and 0 new DRC; `tools/ci_regression.py --baselines full` and
  `tools/bench_history.py check` both pass.
- **3-round interleaved `1t` vs `32t` spread and `video` determinism**
  (`bench/sweeps/2026-11-21_pc-spread-1t-vs-32t/`, table in [PERFORMANCE.md](PERFORMANCE.md)):
  PC in use; sum of medians **273.00 s** at 1 thread vs **267.70 s** at 32 threads (`1.02x`).
  `video` is `202.72 [201.61..204.34]` s vs `196.73 [193.74..205.44]` s (`1.03x`, not resolved)
  and `coldfire` is `57.92 [57.64..58.73]` s vs `58.10 [57.75..59.01]` s (`1.00x`, not resolved);
  the four smallest boards are 1.07x–1.24x slower at 32 threads. All 8 demos (including all 6
  runs of `video`) produced identical session hashes and expansion counts.
- **Proposed PC bars & pause lifted:** proposed PC figures for Lee in section 3, each beside the
  bar he set, which stands until he sets another (decisions 3, 18 and 19; decision 29 for the series), and lifted the recording/output-changing pause across `AGENTS.md`, `README.md`,
  [STATUS.md](../STATUS.md), [BENCHMARKS.md](BENCHMARKS.md) and [PERFORMANCE.md](PERFORMANCE.md).

**Why.** Since 2026-11-21 every timing and every benchmark record is made on Lee's PC (decision
24). Three things that rule needs do not exist. No benchmark record has been made there: the
only figures from the PC are one run per thread count on three boards, which resolve nothing
under about 20% (H9). `tools/bench_history.py` cannot file a PC record as a series of its own,
and until a pull request settles that, no change of output can land (`AGENTS.md`, "How Lee wants
work done"). And the only interleaved A/B harness is Linux-only (J2). Lee's priority is speed on
the PC (decision 27): this is its baseline and its ruler.

**Do, in two pull requests if that is quicker; the harness may land first.**
- **Reach the PC first.** The work needs a session linked to it with the command tool that runs
  on Windows. If it cannot be reached, tell Lee at that moment (`AGENTS.md`) and meanwhile build
  the two tools below on a cloud machine, where their tests run. Look at the clone at
  `D:\github\hyperroute` before using it: on 2026-11-21 at 17:45 UTC it was on `main` at
  `170c3ee`, clean and level with the remote. Build outside the clone.
- **A harness that runs on Windows and Linux,** as a tool under `tools/` with tests. Given two
  or more builds (or one build with different options or thread counts) and a set of boards: it
  runs one process at a time, at least three rounds, the order of the variants rotated each
  round; it records wall time and the process's own processor time by a call both systems have,
  the router's report, and a hash of each session apart from the lines that hold file names; it
  prints per board and variant the median and the range, and marks a difference inside the
  range "not resolved". It takes its boards as the benchmark does (KiCad on the path) or from a
  folder of DSN files with their rule options, as `D:\hr-sweep\boards` holds for all 8 demos.
  The pattern is `bench/sweeps/2026-11-20_micro-ab/ab.py`; the first sweep's findings (H8, H9)
  say why each part is needed. The router exits with 2 when it routed but left connections:
  that is a result, not a failure.
- **Filing.** Teach `tools/bench_history.py` to file a record made on the PC as a series of its
  own (decision 29), with the machine, the compiler and KiCad's version in the record, so that
  `report` and `check` hold both series and never compare their seconds. Move the test that
  ties `FULL_BASELINES` to the newest record (`tests/python/test_tools.py`) to the rule of
  decision 29, and say in the pull request how.
- **The first record.** `main` at one named commit, all 8 demos, default settings, all cores,
  one router at a time. Routed counts, new DRC violations and expansions must equal record
  0015's on every board: five of the eight have never been routed on Windows. A difference is a
  finding to chase before anything else, since the sessions are meant to be the same on every
  platform. The other routers are not run (decision 28): the record says so.
- **The spread.** With the harness: three interleaved runs per board at 1 thread and at all
  cores, on all 8 demos, the PC in use or not as it happens and that said. This is the table
  later items read "the range of the runs" from, and it holds **video's determinism check** (the
  session at 1 thread against all cores), which the first sweep did not run.
- **The bars.** From that table, propose to Lee the PC's figures for the bars this plan still
  states for the 2-core cloud machine: decision 3 and the phase C targets (video, coldfire,
  interf_u), decision 18's total, and decision 19's two starting points. A proposal in the
  decisions table, each with the measured figure beside it; his to set.
- **Lift the pause.** In the same pull request as the first record: `AGENTS.md`'s "until the
  pull request that files the first PC record lands" sentences, `README.md`'s line on
  `bench/history/`, [STATUS.md](../STATUS.md), [BENCHMARKS.md](BENCHMARKS.md) and
  [PERFORMANCE.md](PERFORMANCE.md).

**Output.** None: no router source changes.

**Tests.** The harness: the rotation gives every variant every position; the median and the
range; "not resolved" at, inside and outside the range; a run that exits with 2 is kept and one
that fails is reported; the session hash ignores the lines that hold file names and nothing
else; it runs on the Windows job. The filing: a PC record lands in its series and not among the
cloud records; `report` renders both; `check` passes; the baselines test follows decision 29 and
fails when `FULL_BASELINES` disagrees with the record it should follow. Coverage of the changed
lines at 90% or more.

**Done when.** The first PC record is in the repository in its own series, `bench_history.py
check` passes and the baselines test holds; its routed counts and expansions equal record
0015's, or each difference is explained; the harness is merged with its tests and has produced
the spread table for all 8 demos in [PERFORMANCE.md](PERFORMANCE.md), with video's determinism
check; the bars are proposed in section 3; and `AGENTS.md` no longer says recording is paused.
If the PC could not be reached, the two tools are merged with their tests, the item stays `in
progress`, and what waits for Lee is said in [STATUS.md](../STATUS.md).

### Phase K: added on 2026-11-22, to close the completeness gaps

Six items, from Lee's request of 2026-11-22 and the evidence of section 1, "2026-11-22: the
completeness gaps, cause by cause". Nothing in them is built. Each closes one named class of
unrouted connection; items 14 and 15, which were already here, close the other two. Every one of
them holds to the same bars, written once here and not repeated: **no new KiCad DRC violation on
any of the 8 demos; no demo routes fewer than on the `main` the branch merged; the same output on
every machine and thread count; and the cost named in the item's Done when, in expansions**
(decision 32). Seconds are measured on Lee's PC and nowhere else.

### 36. Pads off the board are not routed and not counted

**Status:** done 2026-11-23

**Why.** Lee, 2026-11-22 (decision 30): "If parts are off the board then don't attempt to route
them, and if all parts on the board have been routed then record that as 100% routed", with
"'off the board' means anything not contained within the bounds of the board outline" and "A
straddling pad should be counted as off board since it wouldn't be manufacturable".
Measured the same day on `main` `a29d38c` (the folder of section 1):
- multichannel_mixer has **44 pads wholly outside the outline, on 19 parts** (C15 to C21, IC3,
  R15 to R25), and none straddling it. They are on 20 nets, 4 of which have every pad off the
  board.
- **All 40 of its open connections have an off-board pad at one end (16) or both (24).** By
  pads, the board has 200 connections (the sum over nets of pads less one) and 160 once the
  off-board pads are left out, which is the 160 the router routes. KiCad's own count agrees:
  with the 44 pads taken off their nets in a copy, the stripped board has 160 open connections
  and the routed board has 0. So the board is complete by Lee's rule today and would read
  160/160.
- **No other demo has a pad that is not wholly inside its outline** (all 8 checked: 4,372 pads,
  one outline each, no cut-out). The rule changes no other board's count.
- The router already leaves these pads alone (`src/router_grid.cpp` gives them no terminal and
  notes "is outside the board outline; not routed"), but by the pad's centre, and it still
  counts their connections: its report says 160 of 200. The benchmark takes its denominator from
  KiCad's count on the stripped board, which is 200.
- Two other routers put copper there: Freerouting 200/200 with 73 new violations and fastroute
  165/200 with 64 (record 0013). Scored by the same rule they can reach 160 at most.

**Do.**
- **One definition, in one place.** A pad is off the board when its copper is not wholly inside
  the board outline: inside the outer outline and outside every cut-out, on every copper layer
  the pad has. A pad that touches or crosses the outline is off the board. With no outline in
  the input, no pad is off the board. Test the pad's shape, not its centre: the router's test
  today is the centre, which calls a straddling pad on the board when its centre is inside.
- **The router.** A pad that is off the board gets no terminal and is not attempted (as today,
  by the new test). A net's connections are counted over its pads on the board: a net with `n`
  pads of which `k` are off the board has `max(0, n - k - 1)` connections, not `n - 1`. The
  report gains `connections_off_board` and the list of those pads; `connections` no longer
  includes them. The summary line reads "routed 160/160 connections (40 off the board, not
  counted)". The note per pad stays.
- **The benchmark and the round trip** (`tools/kicad_roundtrip.py`, `tools/bench.py`): find the
  off-board pads with KiCad's own geometry (the board's outline polygon and each pad's polygon,
  as `bench/sweeps/2026-11-22_completeness-gaps/scripts/offboard.py` does), take them off their
  nets in the copy that is counted, and count both the stripped and the routed board that way.
  Each row carries `off_board` (the connections left out) beside `routed` and `connections`.
  **Every router's row is scored the same way**, so copper another router runs to an off-board
  pad earns nothing; its violations there still count.
- **Never silent.** Wherever a board's count is shown and something was left out, the count
  says so: the results table ("160/160, 40 off-board not counted"), the totals row, the history
  page and the plugin's summary. A board is not shown as 100% unless the excluded count is
  beside it. Totals: 2702/2835 today, with "40 off-board not counted".
- **Existing records are not rewritten.** Records `0001` to `0015` and `pc/0001` to `pc/0004`
  hold 160/200 and stay as filed; `tools/bench_history.py` renders a record without the
  `off_board` field as it does today, with a footnote on the history page that from this
  item's record on, multichannel's 40 are not counted. The other routers' boards from record
  0013 were not kept, so their rows cannot be re-scored: say so beside the table, and do not
  restate their percentages by arithmetic.
- **Gates.** `BASELINES` and `FULL_BASELINES` hold floors on routed counts (160 on this board),
  which do not move; their comments and any printed denominator do. `tests/test_golden.cpp`
  moves only if a synthetic board has an off-board pad: say which.
- **Plugin.** Its summary and its report of what was left use the same count and name the
  off-board pads.
- Update `README.md`, [BENCHMARKS.md](BENCHMARKS.md), [USER_GUIDE.md](USER_GUIDE.md) and
  [ARCHITECTURE.md](ARCHITECTURE.md), and the gap table of section 1.

**Output.** The routes do not change on any demo. The router's count, its report and the
benchmark's score do. A pad that straddles the outline with its centre inside is no longer
attempted: none of the 8 demos has one, so say whether any corpus board does.

**Tests.** The definition on synthetic boards: a pad wholly inside, wholly outside, crossing the
outline, touching it, inside a cut-out, and a board with no outline. The count: a net with every
pad off the board, with one pad on it, with two. The benchmark's score on a board where a
template router connects an off-board pad (it must score the same as if it had not), and that a
row with something left out never prints without the excluded count. The history page for a
record with and without the field.

**Done when.** multichannel_mixer reads 160/160 with "40 off-board not counted" in the router's
report, the benchmark's table, the history page and the plugin; the other 7 demos' counts are
unchanged; every demo's session is byte-identical to `main`'s and its expansions equal; a new PC
record is filed with the field; and no page shows a board as complete with something left out
and unnamed.

**Result (2026-11-23, PR #79; the 2-core cloud machine, KiCad 10.0.8; no time here is a
measurement of speed).**
- **multichannel_mixer reads 160/160, "40 off-board not counted"**, in the router's summary and
  report (`connections_off_board` 40, 44 `off_board_pads`), the benchmark's table and totals,
  and the gate's line; the router exits 0 on it. The 8 demos total **2703/2835**.
- **The definition is `Board::pad_place`:** every shape of the pad's copper wholly inside the
  outer outline and clear of every cut-out, tested on the shapes; touching the outline is off
  the board; no outline, no pad off it. `tools/kicad_roundtrip.py` judges the same from the
  board file with KiCad's polygons, and the two agree pad for pad on all 8 demos
  (`router_agrees`); the gate fails a run where they differ.
- **The other 7 demos:** counts, new DRC (0) and expansions are `main`'s.
- **multichannel_mixer's session is `main`'s byte for byte; its expansions are not equal,**
  which the Done when asked for: 4,414,300 against 5,026,043, because the two second-chance
  phases (611,743 expansions), which ran for nets `main` called incomplete and found nothing,
  no longer run on a board that is complete. Negotiation and clean-up are the same pass for
  pass.
- **Existing records are shown as filed;** the history page says from which record the 40 are
  left out.
- **The plugin's summary** (`tools/kicad_roundtrip.py` `summary`, which both plugins show) says
  "Not counted: 40 connections to 44 pads off the board (not wholly inside the outline)" and
  names the pads (tested; not run inside KiCad here).
- **The PC record with the field is `pc/0006`** (Lee's PC, `8873c92`, `--large-pages`, 2026-11-23):
  multichannel_mixer 160/160 (40 off-board), 2703/2835 (40 off-board) in all, 0 new DRC, the
  expansions of this page on every board. `FULL_BASELINES` takes multichannel's 4,414,300 from it.
- Evidence: `bench/sweeps/2026-11-23_item36-off-board/`. Tests: `tests/test_off_board.cpp`,
  `tests/python/test_off_board.py`.

### 37. The DSN reader loses a pin whose part reference is quoted

**Status:** done 2026-11-23

**Why.** One of coldfire's 18 open connections is not a routing failure. KiCad writes the net
`Net-(BDM_PORT101-P22-Pad26)` as `(pins BDM_PORT101-26 "TA-101"-1)`: the part's reference,
`TA-101`, has a hyphen in it, so KiCad quotes it and the pin number follows the closing quote.
The reader takes that as two pins, `TA-101` and `-1`, finds neither ("warning: net
Net-(BDM_PORT101-P22-Pad26): pin TA-101 not found", "pin -1 not found"), and the net is left
with one pad and nothing to route. The router's report then counts 208 nets and 542 connections
without it and does not list it as unrouted; KiCad counts it open (shown: the DRC report of the
routed board names the two pads, the session has no wire of that net, and `--only-nets` on it
routes "0/0 connections"). With `--escape-planner` it is one of the two connections left
(532/534). No other demo's DSN has a quoted reference in a pin (all 8 searched).

**Do.**
- Read a pin reference as KiCad writes it: a quoted reference followed directly by `-PIN`, and
  a quoted whole (`"REF-PIN"`), beside the bare form. Check what the session writer does with
  such a part, and that KiCad's import takes the session back.
- **A net that loses a pin is not dropped quietly.** If a pin of a net cannot be found, the
  report lists the net and the pin under a field of its own, the summary line says how many
  connections could not be attempted, and the exit status is the one for an incomplete route.
- In `tools/bench.py`, flag a row where KiCad counts a connection open on a net the router's
  report does not list (item 38 carries the table; the check itself belongs here).
- Add the input to `fuzz/regressions` or the reader's tests, with a unit test of the cause.

**Output.** Changes on coldfire only: one more net is routed, so the session, the count and
probably the expansions move. Update coldfire's lines in `BASELINES`, `PLANNER_BASELINES` and
`FULL_BASELINES`.

**Tests.** The three spellings of a pin reference; a reference with a hyphen, a space and a
quote in it; a round trip of a small board with such a part through the writer; the report and
exit status of a net with a missing pin.

**Done when.** coldfire routes 517/534 or more at default settings and 533/534 or more with
`--escape-planner`, by KiCad's count; the net is in the session; the router's count of open
connections equals KiCad's on all 8 demos, or each difference is listed with its reason;
coldfire's expansions within 2% of `main`'s; the other 7 demos byte-identical. The two pads are
through-hole and 4.9 mm apart.

**Result (2026-11-22, PR #78, against `main` `9ecbdb9`; `54edc04`, merged in since, changed no
source file. The 2-core cloud VM, KiCad 10.0.8; no time here is a measurement of speed).**

- **The cause was the tokenizer, not the split at a hyphen.** `src/sexpr.cpp` ended an atom at
  the closing quote, so `"TA-101"-1` reached the reader as the two atoms `TA-101` and `-1`. The
  reader's own split of `REF-PIN` at each hyphen in turn was right and is unchanged.
- **Three more forms were lost the same way, none of them in the 8 demos.** Read from what
  KiCad 10.0.8 exports for a copy of ecc83 with its parts and pads renamed
  (`bench/sweeps/2026-11-22_item37-quoted-pin/`): KiCad quotes a part reference or a pad number
  that holds a space, a parenthesis, or a hyphen after its first character, each on its own, so
  it writes `"TA-101"-1`, `P1-"A-1"`, `P1-"B 2"` and `"R 7"-"A-1"`; and it writes a reference
  that starts with a hyphen or holds a quote bare (`-X--2`, `Q"1-2`). On that board `main`
  reported 14/14 routed and exit 0 with 6 of KiCad's 20 connections open; this branch routes
  20/20, KiCad counts 20/20 after importing the session, 0 new DRC.
- **The fix.** A pin reference with a quoted id is one atom, its ids joined by their hyphen
  with the quotes dropped, and the atom records which hyphen separates them
  (`SNode::pin_dash`); the reader uses it, so `"A-B"-1` is part A-B pin 1 and `A-"B-1"` is part
  A pin B-1. Only that shape is joined: a closing quote followed by a hyphen, and an opening
  quote that follows a hyphen and closes on the same line at the end of the token. Any other
  quote inside a bare token stays an ordinary character, which is what `Q"1-2` needs. A bare
  reference and one quoted as a whole (`"U1-2"`) are split as before.
- **The session writer needed no change**, shown: a session names nets, layers and via
  padstacks, never a part or a pin, and it quotes the net's own name as before
  (`tests/test_ses_writer.cpp`; KiCad's import of both boards above).
- **A pin that is not found is counted and said on every run.** `Board::pins_not_found` and
  `Board::connections_not_attempted` (one connection for each such pin of a net; one fewer for
  a net with no pin found). The command line prints `N more connections not attempted: M pins
  in the DSN not found` after the summary and a `pin not found: net ...: pin ...` line each on
  stderr, with or without `-v`; the report has `connections_not_attempted` and
  `pins_not_found`; and the exit status is 2. Before, it was a warning that only `-v` showed,
  and a board with every other connection routed exited 0. **It is not an error (exit 1, nothing written):** the rest of the board is still
  routable and the copper is still legal, and a DSN from another tool with one stray pin should
  not lose the whole run. **It is more than a warning:** the router's own counts cannot include
  a connection to a pad it never saw, so without the count and the exit status the board reads
  as complete. `connections` and `connections_routed` keep their meaning (what the router saw).
- **The harness names what the router's figures miss.** `tools/kicad_roundtrip.py` reads the
  nets of KiCad's open connections from the DRC report it already makes (`unconnected_nets`)
  and each hyperroute row gets `open_not_reported`: those nets less the report's unrouted
  nets, the nets of its pins not found, and the pour nets the run left alone. `tools/bench.py`
  prints them as a table when there are any. On `main`'s coldfire result it gives exactly
  `Net-(BDM_PORT101-P22-Pad26)`; on this branch's, nothing.
- **The Python reader of Specctra text had the reverse fault.** `tools/session_copper.py` (the
  IPC plugin's reader) let any quote open a string, so a part called `Q"1`, which KiCad writes
  bare, swallowed the rest of the network section ("the (network section never closes"). It
  now reads tokens by the same rules as `src/sexpr.cpp`, with the same cases tested. It never
  read a pin, so coldfire was not affected. `tools/incremental_check.py` reads the wiring
  section with regular expressions and no pins: not changed.
- **coldfire, default settings:** router 526/543 (525/542 on `main`), KiCad 517/534 (516), 0 new
  DRC, 192,475,837 expansions (192,474,031: +1,806, +0.0009%). The session is `main`'s with
  three lines added, the net and its one wire; every other line is the same. The router's 17
  open connections are KiCad's 17, and `open_not_reported` is empty.
- **coldfire with `--escape-planner`:** router 542/543 (541/542), KiCad 533/534 (532), 0 new
  DRC, 287,855,248 expansions (287,853,392: +1,856, +0.0006%). `PLANNER_BASELINES` updated.
- **All seven other sessions are byte-identical.** The saved default sessions from `54edc04`
  and `e5ae357` match in full, including video and both filename headers. coldfire differs
  only by the three lines above. The paired files, SHA-256 hashes and board counts are in the
  [closeout evidence](../bench/sweeps/2026-11-22_item37-quoted-pin/closeout/README.md).
- **All eight open counts agree** in PR #78’s KiCad full gate. Video has 111 open by all three
  counts (router 1360/1471, KiCad 1347/1458, 111 DRC entries). multichannel_mixer had 40
  open on this build, before item 36 changed how pads off the board are counted.
- **PC records and gate floors.** `pc/0005` first recorded the corrected coldfire default
  result. `pc/0006` retained it. `FULL_BASELINES` holds 526/517 and 192,475,837 expansions;
  `PLANNER_BASELINES` holds 542/533 and 287,855,248. The five-board `BASELINES` has no
  coldfire row.

### 38. The cause of every open connection, in the benchmark's own output

**Status:** done 2026-11-23

PC record `pc/0007` carries the causes for all eight demos. All 132 on-board edges matched
a distinct explanation. KiCad excluded 40 multichannel connections, and every session
matched the preceding plain run byte for byte. See the [replay and raw PC evidence](../bench/sweeps/2026-11-23_item38-gap-report/README.md)
and the [benchmark instructions](BENCHMARKS.md).

**Why.** The cause tables of 2026-11-22 were made by hand, with scripts kept beside the evidence
(`bench/sweeps/2026-11-22_completeness-gaps/scripts/`). Every item of this phase, and items 14
and 15, has a Done when that is a count of one class of open connection; without a tool each
session would classify again, differently. `--explain-unrouted` gives a line per pad but no
class, and it does not see a connection the router never knew about (item 37). Item 24 was to
group video's misses by cause and count multichannel's 40; this is the part of it that is done,
turned into something that is run every time.

**Do.**
- `tools/gap_report.py`: from what `tools/bench.py --explain-unrouted` leaves in its output
  folder, one row per open connection and a table per board, with these classes, tested in this
  order, each marked *shown* or *inferred* as the README of the evidence folder marks them:
  off the board (item 36); lost by the reader (item 37); **no blocker** (the router's search
  after the run finds a path with no conflict in either direction: item 39); **reverse only**
  (no conflict on the path itself, only other nets' vertices put in conflict by it: item 40);
  boxed in (no path even with every other net's routing ignored); **fine pitch** (a
  surface-mount pad of a part where a track of the default width does not fit between
  neighbouring pads at the board's clearance: items 29 and 15); **congestion** (the rest,
  split by the number of nets with copper on the path: item 14); a time or iteration limit.
- Per board also: the connections KiCad counts open that the router's report does not list,
  and the reverse.
- `tools/bench.py` writes the table when `--explain-unrouted` is given, and
  `tools/bench_history.py` keeps the per-class counts in a record that has them and shows them
  on the history page beside the routed count.
- Check the classifier against the tables of 2026-11-22: it must give the same counts on the
  same files, which are in the evidence folder.

**Output.** None of the router's. New columns in the benchmark's output.

**Tests.** A report with one pad of each class; a board where KiCad and the router disagree;
coverage as `AGENTS.md` asks.

**Done when.** One command gives the per-board cause table for the 8 demos; on `main` at
`a29d38c` it reproduces the counts of section 1's table (video 93 fine pitch, 10 no blocker, 8
congestion; coldfire 16, 1 and 1 lost by the reader; StickHub 2; interf_u 2; multichannel 40
off the board); and the next PC record carries the counts.

### 39. The last passes run out of budget: connections with a clear path left open

**Status:** done 2026-12-14

**Closed 2026-12-14 (Step C3, PR #164, merged at `652045bc`).** Two surgical additions —
clean-component retention (`GridRouter::keep_clean_part` in `src/router_endgame.cpp`) when a
penalised `second_chance` search introduces conflicts, and a bounded strict 0-conflict clear-path
pass (`GridRouter::starved_clear_pass` with `exact_hard_` in `src/router_search.cpp`, capped at
`25%` of `extra_budget_` over budget-denied nets only) — recovered **`+23` KiCad-verified
connections across all 29 boards** (`+6` demos in
[pc/0017](../bench/history/pc/0017_2026-12-14_pr-164-step-c3-item-39-starved-budget-recovery-on-windows_a3816ae.json):
`coldfire 530 -> 531/534` at `−0.002%` expansions and `no-blocker 1 -> 0`, `video 1,424 ->
1,429/1,458` at `+0.260%` expansions, all 6 other demos byte-identical with `+0` expansions; `+17`
KRT vs `krt-boards/0009` in
[krt-boards/0010](../bench/history/krt-boards/0010_2026-12-14_pr-164-step-c3-item-39-starved-budget-recovery-on-krt-boards_a3816ae.json):
`3,833 -> 3,850/4,688`, `+0.753%` expansions, pre-smooth `no-blocker 29 -> 0` on all four
`fb_t2q_*` boards) with **0 lost connections** and **0 new KiCad 10.0.8 DRC violations on all 29
boards**. Covered by `tests/test_endgame_budget.cpp` (6 Catch2 cases, 92 assertions) and
[Step C3 evidence](../bench/sweeps/2026-12-13_c3-item39-starved-budget/README.md).

**Why.** For 11 open connections the router's own search after the run finds a path that
conflicts with nothing, in either direction: 10 on video and 1 on coldfire (GND, C115-2).
The [verified step 17 capture](../bench/sweeps/2026-11-23_item39-budget-audit/step17.md) reproduced the 11 clear pads on the current router and joined each to its net's phase decisions. Video charged 69,621,487 expansions before repair, left all 85 repair candidates unvisited and denied 85 final units. Coldfire denied GND's seeded pass after cleanup. [Step 18](../bench/sweeps/2026-11-23_item39-budget-audit/step18.md) rejected the 20M repair / 16M final-pass reserve. Coldfire reached 518/534, while video reached 1352/1458 with seven clear misses and exceeded the full gate at +5.2471% expansions. The other six sessions matched and all eight boards had zero new DRC violations. The authenticated supplemental adjudication confirmed synthetic rule-board parity and byte-identical 1-vs-8-worker sessions on coldfire and video under an 8192 MiB scratch cap (matching the default-scratch 2-worker captures) before failing solely on video's strict policy gates.

These are post-route explanations from the 2026-11-22 sweep. The [step 17 budget audit](../bench/sweeps/2026-11-23_item39-budget-audit/README.md)
bounds what those reports establish and describes the per-net admission trace. The penalised
second chance, repair and the second chance after clean-up share a pool with a 65M floor or
10% of the work through negotiation. An admitted attempt can overrun its opening balance.
- **On video, repair and the final pass recorded zero searches and expansions.** The repair
  budget note proves the pool was exhausted before repair searched. Second chance recorded
  93,834,759 phase expansions, including its uncharged passes. Between 65,000,000 and
  93,834,759 were charged. The historical repair notes record gains on 3 coldfire nets and
  5 interf_u nets. Several other demos had zero repair searches with budget still available.
- **On coldfire the second chance after clean-up is cut short.** With the floor raised from
  65M to 400M in a local build (an experiment, not in this plan's pull request), that phase
  goes from 8.0M to 14.9M expansions and routes C115-2: 517/534 by KiCad, 0 new DRC, 3.4% more
  expansions in total (both runs with `--explain-unrouted`, whose searches are counted). interf_u and StickHub do not reach the budget and are byte-identical.
- **On video the same experiment routes 12 more, at a price.** 1359/1458 by KiCad, 0 new DRC,
  and no open connection with a clear path is left; rip-up repair runs (17,207 searches, 5 nets
  completed) and 15 nets gain from a whole-board detour. But the run takes 38.6% more
  expansions (1,117M against 806M, both with `--explain-unrouted`), repair still ends at the
  budget, and the second chance after clean-up still does not run. A larger floor is therefore
  evidence that the connections are there, and not the change to make.

**Do.**
- **Count first.** Per board, in the report: what each budgeted phase asked for, what it got,
  and how many searches it skipped for want of budget. On all 8 demos.
- Give repair and the second chance after clean-up budgets of their own, in expansions, so that
  the second chance cannot spend what they need. Candidates, each measured on all 8 demos, each
  a hypothesis: a floor per phase; a share of the board's negotiation per phase; the second
  chance after clean-up limited to the pads whose surroundings clean-up changed.
- Look at why video's second chance costs 93.8M for what it gains (1,721 searches, 498 failed),
  and whether item 9's exits apply to it.
- `AGENTS.md` rules out "re-running the full second chance after clean-up". This item does not
  re-run it: it lets the one already there run. If the measurement shows that it gains nothing
  on video for its cost, record that beside the rule.
- Items 13 and 14 change the same phases (`src/router_repair.cpp`, the endgame): whichever
  lands second adapts. Item 14 depends on this one, because a region rip-up on a board where
  repair never runs has nothing to start from.

**Output.** Changes on coldfire and video; baselines updated.

**Tests.** A synthetic board where the second chance spends the whole budget and a connection
that repair alone can make is left open today; the same with a connection only the second
chance after clean-up can make; determinism at 1 and N threads.

**Done when.** No demo has an open connection of the class "no blocker" (11 today, as the
evidence folder's classifier counts them, and item 38's table once it exists); repair and the second chance after clean-up run on all 8 demos, or the report says how
much each was cut by; video routes at least 1357/1458 (the 10 with a clear path; the experiment reached 1359) and coldfire at least 517/534 (with item
37, 518); no more than 10% more expansions on video and on coldfire than `main`, and none on
the other six. If the 10% cannot be held, record what each connection costs and put the choice
to Lee (decision 32).

### 40. Paths the search accepts and the conflict count refuses

**Status:** done 2026-12-13

**Follow-up closeout (2026-12-16 — Steps `S12` & `S2`):** Step `S12` merged in PR `#252` (`8d88aa04`, `M = 40M` sequential negotiation marginal-yield stop rule `yield_w4_m40M_p10` + KiCad `10.0.9` alignment, recording [pc/0022](../bench/history/pc/0022_2026-12-16_step-s12-m-40m-sequential-negotiation-stop-rule-on-windows_d12821e.json) [`2,792/2,835`, `879.0M` exp, `256.27 s` router] and [krt-boards/0015](../bench/history/krt-boards/0015_2026-12-16_step-s12-m-40m-sequential-negotiation-stop-rule-on-krt-boards_d12821e.json) [`3,935/4,688`, `2,402.5M` exp, `564.26 s` router], `0/29` new DRC). Separately, Step `S2` (PR `#179` `e11bff3e`) was reopened and merged per Lee's 2026-12-16 approval for `-89.7%` tree visits / `-92.4%` `dist_to_pad` / `-94.6%` FastDiv / `-99.95%` reallocs with byte-identical output across all 29 boards.

The [historical case ledger](../bench/sweeps/2026-11-23_item40-reverse-paths/README.md) identifies the 35 default explanations in PR #76 and records the independent KiCad 10.0.8 native DRC audit of all 35 diagnostic-matched reconstructions (8 clean, 27 refused; original historical vertices unavailable; counts recorded in [PERFORMANCE.md](PERFORMANCE.md)). Item 38 owns the fresh classification on current main. Step 20 ([evidence](../bench/sweeps/2026-11-24_item40-check-agreement/README.md), PR #112, merged with `main` `d65d7b4` on 2026-12-13): the 8 clean paths are all in the 2m rim of a padded via disk, and all 93 errors of the 27 refused are against copper pull-tight moved after the diagnostic search. With rim hits confirmed against exact copper geometry in both directions and the +2m bloat dropped from `count_m_`, no demo has a reverse-only connection, and all 29 benchmark boards have 0 new KiCad 10.0.8 DRC violations: 8 demos (`pc/0015`) route 2,792/2,835 (+88 vs `pc/0014`: coldfire 518 → 530/534 at −39.0% expansions and 534/534 with `--escape-planner`, video 1,347 → 1,424/1,458 at +61.3% expansions, interf_u 198 → 197/200 at −51.3% expansions), and the 21 KRT boards (`krt-boards/0008`) route 3,643/4,688 (+118 vs `krt-boards/0007`, zero losses on any board, −7.2% total expansions). Lee accepted both missed bars as trades (2026-11-24 and 2026-11-30: video's +61.3% expansions for +77 connections, and interf_u at 197/200); see the [independent review](../bench/sweeps/2026-11-24_item40-check-agreement/review.md). Step C2 closeout ([evidence](../bench/sweeps/2026-12-13_c2-item40-closeout/README.md), 2026-12-13): moved `--explain-unrouted` to run after `pull_tight` in its own `explain` phase against re-stamped post-smoothing copper (default routing byte-identical to `pc/0015` on all 8 demos, `reverse-only = 0` confirmed on all 8 demos post-`pull_tight`), resolved both video follow-up pads (`/DQ6` `U10-99` is blocked `fine-pitch` against `/DQ7` and `/TVG5` moved by `pull_tight`; `/TVI1` `U24-107` remains `no-blocker` due to video's late-phase budget exhaustion under item 39), and ran `RouterOptions::self_check` across all 8 demos including `video` with `0` failures (`forward_reverse = 0`, all other counters `0`, byte-identical sessions).

**Why.** For 35 open connections (29 on video, 6 on coldfire) the least-conflicting path the
router finds has **no conflict on the path itself**: every cell of it is free for this net's
track and via. What stops it is the reverse test: with the path stamped, vertices of other nets
count as in conflict (`reverse_cells`), typically one vertex each of four to six different nets.
`AGENTS.md`, "Traps", reads that as the path being clear of the other net's copper and inside
its padded conflict disk (a wider class, or a via). Some of the nets named are a wider class
(GND and +3.3V on coldfire are 0.4 mm wide against 0.2 mm), and many are nets of the same class
as the path, where the two tests are asked the same geometric question from the two ends and
answer differently. 28 of the 35 are fine-pitch pads (22 on video, 6 on coldfire) and 7 are
pads of the PLCC sockets and an SOIC on video. With `--escape-planner` the class grows: on
video it is 59 of the 93 pads then open. **Which test is right is not known** (not measured): if the
forward test is right, these are legal paths refused; if the reverse test is right, the search
is offered cells it cannot use, and spends its tries on paths that are then thrown away.

**Do.**
- **Measure first, with KiCad as the judge.** An option of the diagnostics that writes each
  such path into a copy of the session; import it and run KiCad's DRC. Count, per board, the
  paths that are clean by KiCad and the paths that are not. This step can end the item.
- If KiCad accepts them: find where the reverse count is stricter than the rules (the stamp
  radius rounded up a cell, a via disk applied at a vertex that is not a via, the margin
  counted twice), and make the two tests agree at the legal answer. If KiCad refuses them: make
  the forward test refuse the cell, so that the search looks elsewhere.
- Either way, `RouterOptions::self_check` gains a check that a path accepted by the forward
  test puts no other net in conflict, and the tests run with it on.
- Zero new DRC violations is the gate: a looser reverse test that lets one violation through on
  any of the 8 demos, or on the rule corpus, is not kept.

**Output.** Changes wherever a path sat on that edge; baselines updated.

**Tests.** A synthetic board with a via beside a track at exactly the legal distance, and one
grid cell inside it, tested from both ends; the same for a wider class beside a default one;
`copper_connected()` and the verifier on every case.

**Done when.** The count of KiCad-clean and KiCad-refused paths among the 35 is in
[PERFORMANCE.md](PERFORMANCE.md); the forward and reverse tests agree on every path of every
demo under `self_check`; and either the class "reverse only" (35 today, counted as in item 39) is empty on all
8 demos, with video and coldfire routing no fewer and their expansions no more than 5% higher,
or the reason it cannot be emptied is recorded with a count.

### 41. Every demo complete, or each open connection accounted for; then held by the gate

**Status:** in progress

**Step C10 (2026-12-17, [PR #274](https://github.com/lfarrand/hyperroute/pull/274)).**
After via removal, the router uses the remainder of the item 39 reserve to try one last connection per net.
This change connects two fine-pitch pads on `video`, U10-73 on `/TVG1` and U22-79 on `/CLKCDA`.
The default `video` count increases from 1,432 to 1,434 of 1,458.
Only the two `video` floors in `FULL_BASELINES` increase.
The negotiation stop rule in decision 32 stays the same.

The [pad list](../bench/sweeps/2026-12-17_c10-final-access/README.md#remaining-demo-connections)
identifies the remaining 24 connections on `video`, four on `StickHub` and two on `interf_u`.
The previous ledger classifies 23 of the 30 as fine-pitch cases.
The checks do not prove a physical barrier.
Step C11 waits for C10. A change to a target requires Lee’s decision under decision 33.

**Ledger (2026-12-17).** [PR #263](https://github.com/lfarrand/hyperroute/pull/263) accounts for all 32 demo opens on `pc/0026` (`video` 26, `StickHub` 4, `interf_u` 2) and all 756 KRT opens on `krt-boards/0019`. At `aeab4aba`, 599 rows are grouped under pad access (24 demo, 575 KRT) and two have indeterminate causes. Item 127 checks the ledger against `main` and tests exact pad access, starting with fine-pitch pads. Step `C10` still needs a fix or physical evidence for each demo gap before `C11` sets the floors.

**Why.** Lee, 2026-11-22: get interf_u, StickHub, multichannel_mixer, coldfire and video "to
100% routed". Items 36, 37, 39, 40, 14 and 15 each close a class; none of them owns the total.
Two things are not known today and are not promised: whether video can be routed completely
with no violation at the board's rules with its two planes stripped (no router has done it:
fastroute reaches 1458/1458 with 199 or more violations, and no clean router finishes the
board), and whether the last connection of StickHub is routable (three other routers stop at
225/226, one of them clean; which connection each leaves was not kept).

**Do.**
- After the items it depends on: run all 8 demos, default settings, with item 38's table.
- **For each connection still open, one of two things:** a route (the item's own loop, as item
  15 already plans for video: take the largest class, fix it, repeat, each fix a pull request
  with a synthetic board that reproduces the cause), or a recorded reason it cannot be routed
  at the board's rules, with how that was shown. "Boxed in" by the router's own static search
  counts as shown; "no router has done it" does not.
- Where another router routes a connection we leave: compare its path with our model (item 24's
  tool), and say whether it is legal by our rules.
- **Then raise the floors.** Each demo that reaches 100% gets its floor in `BASELINES` or
  `FULL_BASELINES` set to its total, so that a later change which loses one fails the gate.
- Bring the gap table of section 1, decision 18 and the "longest chains" of section 4 up to
  date.

**Output.** Changes with each fix; baselines updated each time.

**Tests.** Per fix, a synthetic board that reproduces the cause.

**Done when.** By KiCad's count, with 0 new DRC violations, at default settings: interf_u
200/200, StickHub 226/226, multichannel_mixer 160/160 (40 off-board not counted), coldfire
534/534 and video 1458/1458, with the gate's floors at those totals; or, for each connection
short of that, its cause and how it was shown, and Lee's decision on the bar for that board
(decision 33). All 8 demos within the expansions of decision 32.

### Phase L: added on 2026-11-23: placement, with thermals

Eight items, from Lee's request of 2026-11-23 and his answers the same morning (section 1,
"2026-11-23: placement, with thermals"; decisions 35 to 40). **Nothing in them is built,
measured or simulated, and no source named in them was read in full.** They are a second
product beside the router and are worked after everything else in this plan (decision 40).
Every figure given as a bar is a proposal for Lee to adjust.

Every one of them holds to the same bars, written once here and not repeated:
- **With placement off, which is the default, every board's session is byte-identical to the
  `main` the branch merged**, and its expansions are equal.
- **The same output on every machine and at every thread count.** Budgets are counted in
  iterations, never in seconds; seeds are fixed; sums over cells are taken in a fixed order, so
  that a result in floating point does not move with the number of threads. One exception,
  stated where it arises: a run that has to fetch part data depends on what the services
  answer that day (item 43); a run that finds it all in the cache does not.
- **A hard constraint broken is a failure, whatever the score.** Each has a check of its own on
  the result, reported per violation.
- **No new KiCad DRC violation**, courtyards included, on a board placement has changed.
- **Every temperature is reported as a simulation**, beside the assumptions it rests on, and
  never as a measurement or as a pass against a part's rated limit (decision 39).
- Seconds are measured on Lee's PC and nowhere else.

```mermaid
flowchart LR
  i36[36 off-board pads: the definition] --> i42[42 parts in and out]
  i42 --> i43[43 part data from datasheets]
  i43 --> i44[44 current and power inferred]
  i42 --> i45[45 thermal and DC solver]
  i42 --> i46[46 the placer]
  i44 --> i47[47 regions: power or digital]
  i46 --> i47
  i44 --> i48[48 thermal term in placement]
  i45 --> i48
  i46 --> i48
  i17[17 pours and power nets] --> i49[49 place, route, verify]
  i47 --> i49
  i48 --> i49
```

### 42. Parts in and out: what placement reads from the board and writes back

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#233` `a246bffe`, Step `T1`):** Placement board I/O, part classification (`on-board`/`off-board`/`locked`), KiCad group/sheet metadata preservation, and lossless `.kicad_pcb` write-back merged in `src/placement_io.cpp` with Catch2 round-trip tests and unchanged `--place off` sessions.

**Why.** The router reads a Specctra DSN and writes a session. The DSN gives each part's place,
its pads and the board's outline, and `dsn_reader` reads them today. Placement needs more than
that: each part's courtyard, whether it is locked, its fields (a part number, a datasheet
link), the copper thickness of each layer, and the rule areas that forbid parts and not copper
(`README.md` says every rule area is exported today as a full routing keepout, "even
placement-only areas"). And a moved part has to reach KiCad again. Lee, 2026-11-23, in another
session: what a DSN cannot carry comes through "a `.kicad_pcb` reader and writer" (pull request
#83, open when this was written; its decision 34 and its page `docs/KRT_PARITY.md`, decision
K1). That page says a session cannot return moved parts; whether KiCad 10.0.8 applies the
placement section of a session on import was not checked by either session.

Decision 35 is this item's rule: parts off the board are placed, parts on it are not moved by
default, an option allows a full placement, a locked footprint never moves, and a board with no
outline is refused.

**Do.**
- **One reader and writer, not two.** If the `.kicad_pcb` reader and writer is a plan item by
  the time this one starts, this item depends on it and adds only what placement needs. If it
  is not, this item builds it to decision K1 of that page (beside the DSN path, needing no
  KiCad, leaving everything it does not understand in a board file as it found it), and says
  so there. Read that page's notes on KiCad's file versions first.
- **The model of a part**: place, rotation, side, pads (as today), courtyard on each side,
  locked or not, its fields as text, its KiCad `(group ...)` memberships, and its schematic
  sheet path and `Sheetname` where present (preserving them untouched on write-back so item 47
  can seed functional blocks when a board carries hierarchy or groups). The board: the outline
  with its cut-outs, the rule areas with what each forbids, and the copper thickness of each layer.
- **Sort every part into one of three**, by item 36's one definition of a pad off the board
  (its copper not wholly inside the outline):
  - *on the board*: every pad is on the board. A body or courtyard that overhangs the edge
    does not change that (decision 35: a connector meant to overhang);
  - *off the board*: at least one pad is off the board;
  - *locked*: KiCad's lock is set, wherever the part is. A locked part that is off the board
    stays where it is and is named in the report (an assumption: Lee's rule for locks was
    given for the override, not for this case).
  A footprint with no pad (a mounting hole drawn without one, a logo, a fiducial) is sorted by
  its courtyard, or by its anchor if it has none (an assumption).
- **The option.** Proposed: `--place off|missing|all`, default `off`. `missing` places the
  parts that are off the board and moves nothing else. `all` places every part that is not
  locked. The names are a proposal (decision 35 leaves them open); `tools/check_options.py`
  holds the usage text and `README.md`'s table to whatever is chosen.
- **No outline.** With `missing` or `all`, a board with no outline is refused: a message that
  says why, and a non-zero exit. Routing's own rule is untouched (item 36: with no outline in
  the input, no pad is off the board).
- **Write back.** A `.kicad_pcb` in which the moved parts have their new place, rotation and
  side, and nothing else differs from the file read. This item moves no part: it reads, sorts,
  reports, and writes back what it read.
- Update `README.md`, [USER_GUIDE.md](USER_GUIDE.md) and [ARCHITECTURE.md](ARCHITECTURE.md)
  (every new source file is named there, or `tests/python/test_briefs.py` fails).

**Output.** None with `--place off`. With the other two values this item changes no part's
place either; it only refuses, sorts and reports.

**Tests.** The sorting on synthetic boards: every pad inside; one pad outside; a pad crossing
the outline; a pad inside a cut-out; a body overhanging with its pads inside; a footprint with
no pad, with and without a courtyard; a locked part on the board and off it. The refusal with
no outline, for each of `missing` and `all`, and no refusal with `off`. Reading and preserving
KiCad `(group ...)` entries and multi-level sheet paths / `Sheetname` metadata on write-back.
Read and write back with nothing moved, on a file with an object the reader does not know.
The option's documentation.

**Done when.** Each of the 8 demos is read and written back with no part moved, KiCad 10.0.8
opens the result, and its DRC and unconnected counts are those of the file read (say whether
the file is byte-identical or only reads the same, and why). The sorting names, on
multichannel_mixer, the parts that hold item 36's 44 off-board pads (19 parts) and no part on
the other 7 demos. With `--place off` every session is byte-identical to `main`'s.

### 43. Part data: looked up in the run from pcbparts.dev and Zenode, and cached

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#241` `984a41a6`, Step `T2`):** Part-data lookup, provenance tracking, typical-vs-maximum separation, and deterministic local caching merged in `src/part_data.cpp` with offline recorded-response tests and zero network calls when placement is off. Standalone CLI exposure is tracked in item 91.

**Why.** Decision 38, Lee's words: "you would need to look up the datasheet attributes for the
absolute values", and then: "lookup inside every run, using https://pcbparts.dev/ and
https://zenode.ai/. Once the values are known they should be cached, so subsequent runs use the
cached values rather than incurring another API call." He has a Zenode subscription, and a run
may use "as much as it needs" of it. So there is no separate step for the person running the router: a run that needs a part's figures gets
them itself, once, and keeps them.

**What was read about the two services** (2026-11-23: each one's front page, and the
descriptions of their tools as connected to Lee's desktop app. **Neither's terms, privacy
policy or API documentation was read, and no call was made to either.**)
- **pcbparts.dev** describes itself as an MCP server for AI coding tools, at
  `https://pcbparts.dev/mcp` over HTTP, with no API key or login; connecting means agreeing to
  its terms. It searches JLCPCB's parts with their specifications, datasheets, footprints and
  pin-outs, and gives price, stock and datasheet from Mouser and DigiKey. Its page names no
  REST API, and does not list ratings or thermal figures as such. It is run by one person as
  an independent project. Its tools' descriptions add three things that matter here: the
  DigiKey lookups "share a small daily limit across all users: one part per call, not whole
  BOMs"; a JLCPCB record can carry a note where a listing mixes typical and maximum figures (a
  transistor's on-resistance is named); and some records cite a reviewed manufacturer's value
  with its conditions and source.
- **Zenode** describes itself as a component search engine that reads a part's datasheet,
  application notes and errata and answers a question about it, showing where in the document
  the answer was found. Its front page names no API, price or limit. Its tools return a part's
  record (specifications, datasheets, lifecycle) and answer a question put to a part's
  datasheet with a cited text answer; a usage tool reports, for the billing period, the part
  records returned and the AI spend in cents. So it is metered, and it has an HTTP API of some
  form that was not read.

**Do.**
- **Read both services' terms and API documentation first, and write down what they say.** Lee
  has said that pcbparts.dev's terms allow a router anyone can run to call it (decision 38; the
  session that wrote this did not read them), so that is not a question to stop on. What is
  still to be read: its limits, and how to stay inside them. It is free, run by one person,
  and shares a daily limit among all its users, so a board is sent through it once and never
  again. For Zenode: whether its terms allow calls from a program and not only from its own
  tools, and its limits. A person who runs HyperRoute without a Zenode key of their own gets
  pcbparts.dev and the defaults, and the report says so; Lee's key is his and is not shipped.
  If Zenode's terms do not allow this use, or a limit of either service would be exceeded by
  an ordinary board, stop and tell Lee; writing to either operator is his to do or to ask for.
- **Start with a count.** Per demo, and per board of any other corpus then in the repository:
  how many parts carry a part number, how many a datasheet link, how many neither. If almost
  none do, the defaults below carry the item on these boards, and the lookup is proved on a
  board that has part numbers: say which.
- **The lookup is part of the run.** A run that needs part data (placement on, or item 17's
  widths from current) resolves each distinct part the cache lacks, then goes on. **A run that
  needs no part data makes no call and opens no connection**, so every route made today is
  made as it is today, and CI never reaches the network.
- **The order for one part:** the cache; then pcbparts.dev (free, structured, and able to take
  many parts in one call for JLCPCB's catalogue); then Zenode for what is still missing
  (thermal resistances, limits and derating are the likely ones); then defaults by kind and
  package, labelled as defaults. One request per distinct part, never one per footprint, and
  never a whole board through the DigiKey or Mouser route.
- **The cache** (assumed: a file beside the board, so that it travels with the board, can be
  read and corrected, and can be committed). One entry per distinct part. Each value has its
  unit, its source (the service, and the document and page where given), the conditions it
  holds under, whether it is a typical, a maximum or a minimum figure, how it was read (a
  structured field, a datasheet answer, a default) and the date. A part for which nothing was
  found is recorded too, with its date, so that it is not asked for on every run; it is asked
  for again after 30 days (a proposal). A value a person has corrected is marked and is never
  overwritten. A cached value does not expire (a rating does not change); an option asks for
  everything again. The file is written whole or not at all, and two runs at once do not
  damage it.
- **When a service cannot be reached** for a part the cache lacks: the run stops, names the
  parts and exits non-zero. An option lets it go on with labelled defaults; a default is never
  written to the cache as if it were a value. (An assumption: Lee has not said.)
- **Say what this does to the rule on output**, in `AGENTS.md`, in the same pull request. With
  everything in the cache, a run's output is a function of the board, the options and the
  cache, the same on every machine and at every thread count. A run that fills the cache
  depends on what the services answer that day; its report lists every value fetched in that
  run. The benchmark and the gates run from a committed cache with the network refused.
- **Zenode is metered, and a run may use as much as it needs** (Lee, decision 38). Its key is
  read from the environment, is never printed, and is in no file of the repository, no log and
  no pull request. So that "as much as it needs" stays small: a part is asked about once, its
  questions go in as few calls as the service allows, and nothing is asked that the cache or
  pcbparts.dev already answered. The run reports how many calls it made and what the service
  says they cost. A limit is an option, off unless it is given. When the subscription's
  allowance is used up and the service refuses, that is a service that cannot be reached: the
  rule above applies. A datasheet answer is text written by a model, with a citation: turn it into a
  number, a unit and its conditions, keep the citation, and store nothing whose answer cannot
  be read that way or has no citation.
- **The attributes** (a first list): current and voltage ratings; on-resistance, forward
  voltage, winding resistance and saturation current; quiescent and typical supply current; a
  regulator's current limit and reference voltage; thermal resistances, junction to case and
  junction to board where given; the maximum junction or ambient temperature, and a derating
  curve where there is one.
- **The manufacturer's document first.** Where a catalogue's field and the manufacturer's
  datasheet disagree, the datasheet stands and both are kept. A typical figure is never stored
  as a maximum; where a listing does not say which it is, the value is stored as unknown kind
  and is not used as a bound.
- **How the call is made is a choice to record.** The router has no network code today (no
  HTTP, socket or TLS library is named in `CMakeLists.txt`, `src/` or `include/kr/`). Either
  the binary gains a client and a dependency, or the run starts a helper that does the
  fetching. Write down both, what each costs on the three platforms, and which was chosen.
- **Measure how well it reads.** Take 50 values from the cache across kinds of part and check
  each by hand against the manufacturer's datasheet: how many are right, how many wrong, and
  apart from those how many took a typical for a maximum or missed the conditions.

**Output.** None for a run that needs no part data. For one that does, nothing yet: this item
fills the cache, and items 17 and 44 are what use it.

**Tests.** None reaches the network: the services are stood in for by recorded answers. A part
in the cache costs no call (count the calls); a part not in it costs one, and none on the next
run; a part with nothing found is not asked for again until its date; the refresh option; a
corrected value survives; an unreachable service stops the run and names the parts, and the
option goes on with defaults that are not cached; a limit, when one is given, stops the asking, and with none given the asking is not cut short; no part is asked about twice in one run; the key
appears in no output; an answer with no citation is not stored; a typical figure cannot be
written into a maximum field; a run with placement off opens no connection.

**Done when.** Both services' terms are read and what they allow is recorded. The count above
exists, and so does what the first run of each demo cost at Zenode, as the service reports it.
Every demo has a cache; a second run of each makes no call and gives the output of the first.
The 50-value check is recorded with its three counts and each wrong value's cause: if the wrong
values are more than 2 in 50, or one of them is a typical taken for a maximum, the item says
what is to change before item 44 rests on the cache, and stays open until it has. With placement
off, every session is byte-identical to `main`'s and no connection is opened. `AGENTS.md` says
what a run that fetches depends on.

### 44. Design current per connection and power per part, inferred from the circuit

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#242` `b6caad66`, Step `T3`):** Circuit-inferred per-connection design current and per-part power model with derivation chains, overrides, and unchanged routes when part data is absent merged in `src/current_infer.cpp`. Standalone CLI exposure is tracked in item 91; real-board calibration with independently known currents awaits Lee's boards (`W4`, item 5).

**Why.** Decision 38, Lee's words: "infer the likely run-time current and power based on the
arrangement of the parts". It is also what item 17 waits for: its first "not decided" is where
a connection's current comes from, its second is "per net or per connection", and its last
says a check of copper "needs a model of where current enters and leaves the net, which the
input does not give today". This item is that model.

What the arrangement can give with some confidence is an upper bound: a connection cannot
carry more than the smallest limit on its path (a fuse's rating, a regulator's current limit,
a connector pin's rating, an inductor's saturation current, a current-sense threshold). That
is the figure a trace is sized for, and it errs wide. What it gives poorly is a typical
figure: a microcontroller's current depends on its firmware, a connector's on what is plugged
in, a switching loss on a frequency and a duty cycle that component values and firmware set.
Voltages are not in the netlist either. **All of this is our reading; nothing was tried.**

**Do.**
- **Find the boards to judge it on, first.** Boards whose currents are known from somewhere
  else: a published reference design with a stated load, or a board of Lee's with its design
  figures (item 5). None is in the repository. If none can be found, say so and ask Lee before
  building: without them the Done when cannot be met.
- **A bound per pad, then a figure per connection.** Each pad of a net is a source or a sink
  with a bound on its current, from the part data and from the limits upstream of it. A
  connection's design current follows from the net's tree: the sum of the bounds on the side
  of the connection away from the source. So it is per connection, not per net (a rail's trunk
  carries more than its taps), and it is known once the router has chosen the net's tree.
- **Voltages**: from a regulator's feedback divider and its reference voltage where that
  pattern is recognised; otherwise from the rail's name, which is a convention. Each voltage
  says which.
- **Power per part**: conduction loss from the current bounds and the looked-up resistances
  and forward voltages; a linear regulator's drop times its current; an integrated circuit's
  supply current times its rail. A switching loss is given only where a frequency is known;
  where it is not, the figure says that a term is missing. Each power is an estimate with a
  range, not a bound.
- **Every figure says how it was reached**: the chain of parts and limits behind it, and
  whether it is an upper bound, an estimate or a default. In the report and in a form a person
  can read.
- **An override.** A figure may be given by hand for a board the inference gets wrong. It is
  an escape, not a requirement, and a figure that was overridden says so.
- **A board with no part data routes exactly as it does today** (item 17's own rule).
- A pure function of the board and the part-data file.

**Output.** None by default: the figures go to the report. Item 17 is what turns them into
widths and pours.

**Tests.** Small circuits with a known answer: a fuse, a regulator and three loads (each
connection's bound); a net with a trunk and two taps of different currents; a regulator whose
output follows from its divider; a pattern the inference does not know (it must say so, not
guess); a board with no part data; an override.

**Done when.** On at least three boards with independently known currents: no connection's
inferred design current is below the known figure (below is the dangerous direction: report
every such case by name); how far above it is, as a ratio per connection, is recorded with its
spread; every figure carries its derivation; item 17 can read the figures; and a board with no
part data gives the session it gives today. Decision 38 is brought up to date in the same
pull request. Record any changes the inference requires to item 17's current-source and
per-connection design notes for its owner to apply.

### 45. A thermal and DC solver on the board's copper, verified without hardware

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#234` `21298e68`, Step `T4`):** Coupled steady-state DC IR-drop, multi-layer thermal solver, closed-form verification tests, and min-cut copper cross-section bottleneck analyzer merged in `src/thermal_dc.cpp` with all temperatures explicitly labelled simulated. Large-board solver scaling follow-ups sit in item 96.

**Evidence review (2026-12-17).** The closeout records the merged solver. [PR #234](https://github.com/lfarrand/hyperroute/pull/234) deferred the routed-demo resource measurement and independent solver check. No matched thermal comparison was found in the tracked tree or the reviewed history. Item 150 carries the missing evidence, including the synthetic-load demo record. Item 59's FieldCraft note concerns meanders.

**Why.** Lee asked for thermal modelling of components and of traces, and whether the finite
element method can be used. Section 1 has the answer in full: yes for the physics. He has no
measured board (decision 39), so this item can show that the solver solves its equations and
cannot show that the equations describe a real board. It is useful before any placer exists:
run on a routed board, it is the check of copper against current that item 17 lists as not
decided, for tracks and for pours alike.

**Do.**
- **The model.** Each copper layer a conducting sheet whose conductance is the copper's
  conductivity times that layer's thickness; the layers joined through the dielectric and by
  vias; a film coefficient and an ambient temperature on each outer face. Heat enters as each
  part's power (item 44, or given by hand) and as the heat of current in the copper.
- **Current first.** Per net, with current in and out at its pads: solve for voltage, take the
  heat from the current density, solve for temperature, correct the copper's resistance for
  temperature, repeat a fixed number of times or to a fixed tolerance. Steady state only: a
  pulsed load needs heat capacity and a solve in time, and is not in this item.
- **The grid.** Start on a regular grid (the router's, or a multiple of it) with linear
  elements. Then a refinement study on a narrow neck and on a thin trace beside a pour: if the
  regular grid cannot resolve them at a cost the PC can pay, say so with figures, and only
  then consider a mesh that follows the copper.
- **The solve.** Conjugate gradients with a preconditioner; multigrid if the count of
  iterations asks for it. CPU first (`AGENTS.md`). Sums in a fixed order, so the result is the
  same at 1 and at N threads.
- **Material figures from primary sources, in one table, each cited:** copper's and the
  laminate's conductivity, electrical and thermal, and copper's change of resistance with
  temperature. The film coefficient is an option with a pessimistic default; say where the
  default comes from.
- **The report.** Per part: its temperature rise. Per connection: its current, the highest
  current density, the voltage drop, the hottest point, and the narrowest copper beside the
  width its current needs. Per pour: the same at its narrowest path (a pad's spokes, its vias
  or a neck: whichever is smallest). Every figure under the line "simulation, not validated
  against a measurement", with the film coefficient, the ambient and the copper thicknesses
  used.
- **Show the bottleneck.** For a named source and load, locate the smallest copper cross-section
  that all current between them must pass. Include pad exits, tracks, filled zones and via
  barrels, accounting for parallel paths. Give the layer, coordinates and contributing copper
  so the designer can select the restriction on the board. Report cross-section in mm² and
  list the assumed layer thicknesses and via plating beside any estimated current rating.
  [HeyPCB's Quack Core copper measurements](https://github.com/HeyPCB/quack-core#measured-copper-on-the-current-path)
- **Verify without hardware.** Cases with a closed-form answer: a uniform strip carrying a
  current (its resistance, its voltage drop, and its temperature along its length with surface
  loss); a small source on a large sheet with surface loss; two layers joined by a dielectric,
  in the limits of a very thin and a very thick one. The order of convergence under
  refinement. Heat in against heat out. Solve one board with HyperRoute and an independent
  open solver. Try FieldCraft's steady-state heat solver first on a uniform copper trace on
  a substrate. Apply the same total heat (`I²R`) uniformly in the trace in both models.
  Match the geometry, material properties, ambient temperature and cooling at the boundaries.
  Compare the temperature rise along the trace and report the largest difference after mesh
  refinement. Agreement checks the thermal calculation under those assumptions. Accuracy on
  hardware still needs a measurement.
  [FieldCraft thermal solver](https://github.com/tangency-labs/fieldcraft/tree/v0.9.1#readme)
- **A stand-in for validation, to be read before it is trusted:** manufacturers state a
  junction-to-ambient figure measured on a standard test board. Modelling that board with the
  part on it and comparing would test the model against a measurement someone else made. It
  covers one part in still air on one construction, and not a neighbour's heat or a trace. The
  standards and one datasheet's conditions have to be read first; if they do not give enough
  to build the model, record that and leave it.

**Output.** No route changes. A new report, asked for by an option.

**Tests.** Each closed-form case within its tolerance; convergence; a board with no current
and no power gives no rise; symmetry (a mirrored board gives the mirrored answer); heat in
equals heat out; the same result at 1 and N threads; the report never prints a temperature
without its label and assumptions. On a wide pour fed through a single narrow neck, selecting
the reported bottleneck must land on that neck. Add a second feed in parallel and check the
reported cross-section against the sum of the two known neck areas.

**Done when.** The closed-form cases agree within 2% on the finest grid tried, and the order
of convergence is reported; heat in and heat out agree within 0.1%; one routed demo is solved
with currents made up for the purpose and labelled synthetic, its time and memory recorded on
Lee's PC against its cell count; the comparison with the independent solver is recorded, each
difference over 5% explained; the material table cites its sources; and no page calls any of
it validated.

### 46. The placer: weighted wirelength, hard constraints, scored by routing

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#237` `0575ea92` + `#251` `cc77bd42`, Step `T5`):** Deterministic analytical global placer, legalizer (including `PlacerMode::Missing` legalization fix in `#251`), local-search refiner, and optional declarative block-floorplan schema merged in `src/placer.cpp` and wired into unified CLI (`--place`). Scaling follow-ups sit in item 96.

**Why.** Decisions 35 and 37. The method proposed is analytical placement: one smooth
objective of weighted wirelength and density, lowered step by step, then made legal, then
improved by swaps. Cypress (section 1) is the nearest published work for boards; KiCad Routing
Tools anneals over several seeds and judges the best by a fast route. Neither was read in
full, and neither's figures say anything about this router. What HyperRoute has that a placer
usually lacks is a fast router of its own: a candidate can be scored by routing it.

**Do.**
- **Read first, and write it into [LITERATURE.md](LITERATURE.md):** Cypress's paper in full,
  the placer it builds on, and KiCad Routing Tools' placement. For each: the objective, how
  rotation and the two sides are handled, how it is made legal, and what it reports on boards.
  Read Cypress's licence in its repository before any thought of reuse: its page showed
  Apache-2.0 on 2026-11-23 and a mirror showed another, the licence file itself was not read,
  and this project is AGPL-3.0-or-later. An idea needs no licence; code does.
- **A corpus with a reference.** (a) multichannel_mixer as it is: 19 of its parts are off the
  board (item 36), which is `missing` on a real board. (b) Each demo with one part in ten
  taken off the board by a tool, the designer's own placement kept as the reference; label it
  synthetic and pin it as item 25's stand-in is. (c) Each demo under `all`, against the
  designer's placement. (d) Cypress's benchmark boards, if their licence allows and they can
  be read.
- **Withhold the original coordinates.** For (b) and (c), keep the designer's board in the
  evaluation harness. Give both placers the same input built from the netlist, local footprint
  geometry, outline, rules and declared mechanical constraints. Keep fixed and locked parts
  at their real positions. For each movable part, discard its original coordinates before
  planning. If the file needs a staging position, assign one by refdes on an off-board grid.
  Strip the designer's routes and hints derived from movable parts' old positions, including
  their absolute pad locations, reference targets and regions fitted to the original layout.
  Keep the permitted side and rotations. Use this input for seeding, mechanical placement,
  gap search and repair.
  Copperhead's reuse path passes reference targets to every variant, and mechanical placement
  and recovery can still read them with attraction set to zero. See its
  [variant loop](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/engines/reuse/run.ts)
  and [fallbacks](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/engines/reuse/phases.ts).
- **Global placement.** The movable parts are those decision 35 names for the mode; every
  other part is a fixed term and an obstacle. A moved part is turned in quarter turns only, and
  stays on its side unless an option allows both (two assumptions; a part that is not moved
  keeps whatever angle it has). Per-net weights are an input (item 47
  sets them; here they are uniform).
- **Optional functional-block floorplan input.** Accept an optional declarative floorplan file
  (from a designer or an external AI agent) grouping parts into named functional blocks (by
  part refs/globs, schematic sheet, or KiCad group) with optional soft target regions, board
  side preferences, inter-block `keep_away` or adjacency preferences, and opt-in hard fences
  (for example shield cans or HV isolation). Treat block regions as soft pulls and cohesion
  terms by default rather than rigid bounding boxes, because real blocks interlock and can be
  non-convex (as in [Yashiro's EasyNMR rev8](https://x.com/yashiro_ld/status/2126584187654443507)
  block 16). Reject unknown keys at load time, flag unresolved part references, and run
  pre-placement feasibility checks (overfull exclusive zones, fixed parts conflicting with
  hard fences) before searching, following [KRT's floorplan-intent schema](https://github.com/drandyhaas/KiCadRoutingTools/blob/main/docs/floorplan-intent.md).
  The placement stays a deterministic function of `(board, floorplan, options)`; the same
  reference-free boundary applies, so evaluation runs must never fit block zones from movable
  parts' original coordinates.
- **Try phased placement alongside the analytical placer for `missing`.** Start with
  multichannel_mixer's 19 off-board parts, then repeat on the eight synthetic cases in (b).
  Use the same movable parts, allowed rotations, uniform net weights and legality checks for
  both methods. In the phased candidate, place constrained anchors first, then the parts that
  connect to them. Use a preferred position as a soft pull towards the connected pads. Search
  interior gaps on the placement grid as well as the perimeter of the parts already placed.
  Rank legal poses by pad-to-pad distance, with fixed tie-breaks. Leave electrical class
  weights to item 47. This candidate needs no model.
  Copperhead's [phase order](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/engines/reuse/phases.ts),
  [soft targets](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/engines/reuse/compile.ts)
  and [free-space search](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/engines/reuse/freespace.ts)
  are the implementation references. Its [StickHub comparison](https://x.com/copperheadhq/status/2126231330077954139)
  compared rule-written and model-written plans. The rules left 14 parts unplaced.
- **Make it legal.** No two courtyards overlap; every pad is on the board by item 36's
  definition; no part in a rule area that forbids it; parts on a placement grid.
- **Improve.** Moves, swaps and turns that lower the score and keep it legal. If an early
  placement blocks the only pocket large enough for a remaining part, try relocating the
  blocker within a fixed move budget if it is movable. Copperhead's [five-part local search](https://github.com/copperheadhq/copperhead/blob/fcd823dfdf2eb1c42b0b26c69987f5b31978d9ed/.github/pr-assets/393/README.md)
  cut estimated wirelength from 74.460 to 33.607 mm while eight connections stayed open.
- **The hard constraints, each with a check of its own** (a first list, a proposal under
  decision 37): courtyards do not overlap; every placed part's pads are on the board; rule
  areas; fixed and locked parts have not moved, to the last digit; and between the pads of two
  nets whose rules ask for a clearance, the gap is at least that clearance, so that a placement
  cannot make a high-voltage rule impossible to route. Access for assembly and rework has no
  rule in the input today: it is not checked until Lee gives one.
- **A part that does not fit** is left where it was and named, with a non-zero exit.
- **Score by routing.** Inside the loop the score is the smooth one. Measure how well it
  predicts the routed result (routed count, vias, length) across candidates of one board
  before relying on it. The last few candidates are routed, and the choice among them is by a
  fixed ranking: no new DRC violation, then routed count, then vias, then length.
  Route the whole board from scratch for each finalist and for the original designer placement
  with the same settings and expansion budget. Copperhead's synthetic `decoupling-far` case cut
  half-perimeter wirelength from 72.0 to 32.8 mm while its routing probe fell from 100% to
  50% completion. Its later reuse benchmark routed only critical nets.
  [B2 results](https://github.com/copperheadhq/copperhead/blob/02dba4ce3ab4a4473bad49099acfc27c0382f424/bench/reports/B2-2026-09-06.md)
  and [reuse benchmark protocol](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/docs/src/content/docs/concepts/routing.md).
  Report unplaced parts and use the board's original connection total for both, including connections
  to parts still off the board. Record where the wirelength estimate and the routed result
  prefer different candidates for item 61.
- CPU first. Fixed seeds and iteration counts.

**Output.** None with `--place off`. With `missing` or `all`, parts move.

**Tests.** Two parts and one net end side by side and legal; a fixed part does not move; a
locked part does not move under `all`; no output ever has an overlap (try a board too full to
place: it must say so); every hard constraint has a synthetic board that breaks it and a check
that reports it; the same result at 1 and N threads; `--place off` leaves the session as it
was. For the floorplan input: unknown keys are rejected with a clear error, unresolved refs and
overfull exclusive zones fail pre-placement checks, soft block regions pull members without
forcing illegality, `keep_away` separates two blocks on a synthetic mixed-signal fixture, and
a hard fence rejects intrusion. Test the reference boundary with two designer boards that differ only in the original
coordinates of the same movable parts. Prepare each independently. Require byte-identical
placer inputs and, for each method, byte-identical placement results, including on a fixture
that forces the fallback search. Include an overhanging connector and a footprint-owned
antenna keepout so the geometry checks distinguish the body, pads and restricted area.

**Done when.** **multichannel_mixer under `missing`:** its 19 parts are placed with no hard
constraint broken and no new DRC violation, and the board is then routed: say how many of its
200 connections, against the 160 that can be routed today (proposed bar: 195). **The synthetic
set (b), on all 8 demos:** a legal placement on every one; routed connections at least 98% of
what the same router routes on the designer's placement; total routed length within 15% of it
(both proposals). **Under `all`:** the figures are recorded against the designer's placement
and no bar is set until they are seen. The correlation between the smooth score and the routed
result is recorded. File the hash of each reference-free input beside its evaluator-only
reference hash and the corresponding whole-board control result. Times are from Lee's PC.

### 47. Regions and nets: power or digital inferred, and the weights and constraints of each

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#236` `23ab36c1`, Step `T6`):** Functional-region and net classification (`power`/`digital`/domain blocks) and placement rule synthesis merged in `src/region_infer.cpp`. Item 175 carries the missing labelled comparison and deterministic SVG block-floorplan preview. Scaling and parity follow-ups sit in items 96, 102 and 115.

**Why.** Decision 36: one placer for power stages and for dense digital boards, the character
inferred at run time, per region and per net. The two paths are two sets of weights and
constraints. It also carries the signal-integrity part of Lee's request, as constraints and
weights and not as a field solve.

**Do.**
- **A hand-labelled set, first.** The demos and whatever other corpus is then in the
  repository, each part given a region and each region a label by a person: power, digital, or
  neither. Lee named two kinds; say how many parts fall in neither, and treat them by the
  digital set with no rule of their own until he says otherwise.
- **Find the regions (generalized to named functional blocks).** Seed blocks from an optional
  declarative floorplan file (item 46) first, then from native KiCad `(group ...)` entries and
  multi-level schematic sheet paths / `Sheetname` read by item 42 where present, and fall back
  to automatic grouping when absent (on the 21 `.kicad_pcb` boards in `bench/corpus/krt`, 0
  carry KiCad groups, 10 carry multi-level sheet paths — of which only 4 have multiple named
  sub-sheets, 4 are `fb_t2q_*` variants with one sub-sheet, and 2 carry UUID paths without
  sheet names — so native hierarchy alone is not enough). Automatic candidates: connected groups
  once the power and ground nets are set aside; a clustering of the netlist (the hypergraph
  partitioners of the third literature round have a use here: section 1). Judge each against the
  hand labels before choosing.
- **Domain isolation and signal-flow adjacency.** Beyond the automatic `power` and `digital`
  rule sets of decision 36, let named blocks carry domain labels (such as analog/RF RX, TX/PA,
  clock, split LDOs) with inter-block `keep_away` separation and signal-flow adjacency weights
  passed to item 46's placer, without changing the automatic power/digital defaults when no
  domain intent is supplied.
- **Deterministic SVG block-floorplan preview.** Emit an optional deterministic SVG diagram of
  the board outline, footprint geometry, back-side hatching, DNP outlines, mounting holes,
  translucent soft block envelopes, and a numbered domain-grouped legend (modelled on
  [Yashiro's EasyNMR rev8](https://x.com/yashiro_ld/status/2126584187654443507) floorplan view)
  so a designer or AI workflow can inspect block assignments and domain boundaries before
  committing placement or routing.
- **The evidence**, read from the board and the part data: a net's width and clearance class;
  a high-voltage rule; pairs and length or skew rules; a part's pin count and pitch; its kind
  (an inductor, a power transistor, a bulk capacitor); pins per unit area; and, strongest
  where they exist, item 44's currents and powers. A board that carries none of it gets the
  defaults and says so.
- **No cliff.** Weights vary smoothly with the evidence wherever that can be done. Where a
  switch must be hard, the report gives the decision and the evidence for it, and an option
  forces either set.
- **The power set**: the area of a switching loop made small, where the loop is recognised
  (the switch, the diode or second switch, the input capacitor); net weights by current where
  it is not; room for the width item 44's currents ask for; creepage as a hard constraint;
  the thermal term weighted up (item 48).
- **The digital set**: a decoupling capacitor near the pin it serves, with a largest distance;
  room to escape round a fine-pitch part; the parts of a length-matched group placed so that
  the lengths can be met; the parts of a pair in line. Reference planes are routing and pours,
  and are not here.
- **Nets that cross from one region to the other** (a gate drive, a current sense) get a rule
  of their own: short, and for a sense pair, taken from the part's own pads.
- The board, the part-data file, the optional declarative floorplan and the placement options
  determine the block assignments and weights. Those same inputs and the preview options
  determine the SVG.

**Output.** Changes placements when placement is on. Writes the SVG preview on request.

**Tests.** A synthetic board for each kind of evidence; a small edit near a switch changes the
weights by a small amount; the forcing option; a board with no evidence; a mixed board whose
two regions get different sets; seeding blocks from KiCad groups/sheets and from a declarative
floorplan file; inter-block `keep_away` separation between noisy and sensitive domains; and
byte-identical SVG previews across runs with the same inputs and options. Toggle the preview
and check that the block assignments, weights and placements stay the same.

**Done when.** On the labelled set the inferred label agrees with the hand label for at least
90% of parts (a proposal), with every disagreement listed. With the two sets on, against
uniform weights, on every labelled board and each with its own figures: a power region's loop
area is smaller, a digital region's decoupling distance is smaller, no hard constraint is
broken and no fewer connections are routed. Where that does not hold, the figures are recorded
and uniform weights stay the default there.

### 48. The thermal term in placement: each part's heat superposed, corrected by the solver

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#244` `8f22ce48`, Step `T7`):** Superposed thermal kernel, periodic full-solver correction, and inductor/capacitor derating benchmark merged in `src/thermal_placement.cpp` (reproducing item 46 identically when every power is zero). Large-board scaling follow-ups sit in item 96.

**Why.** Lee's example: an inductor heats the capacitors beside it and they derate. The placer
has to see that while it is still choosing, and a full solve for each candidate is too slow.
Because the problem is linear, each source's response can be computed once and summed
(section 1; two older sources do the same).

**Do.**
- **The kernel.** The response to one unit of heat, from item 45's solver, on the board with
  an assumed copper model: its planes and pours as they are if it has them, otherwise a stated
  fraction of copper on each layer. On a uniform board it is the same wherever the source is,
  and the whole field is one convolution.
- **Where that breaks**, near an edge and where the copper is uneven: correct it by a full
  solve every fixed number of steps. Measure the kernel's error against the full solve on
  random placements of each corpus board; that error decides how often the full solve runs.
- **The term.** A part's predicted rise is its own plus its neighbours'. The penalty grows as
  a part nears its limit less a margin. Limits and derating come from the part data (item 43),
  not from a guess at which kinds of part are sensitive.
- **Ranking only** (decision 39), with the pessimistic film coefficient.
- **Show the trade.** On one board, peak rise against routed length as the term's weight
  goes up.
- The convolution has to give the same answer at 1 and N threads and on every platform: say
  how (an implementation of our own, or a library used in a way that guarantees it).

**Output.** Changes placements when placement is on and part powers are known. With every
power zero, none.

**Tests.** Two heat sources move apart under the thermal term alone; a hot part moves away
from a part with a temperature limit until the limit is met or a constraint binds; the kernel
against the full solve; every power zero gives item 46's placement, byte for byte.

**Done when.** Lee's example on a synthetic board, labelled so (an inductor with a stated
power and capacitors with a stated limit): with the term on, the full solver's predicted rise
at the capacitors is lower than with it off, by a stated amount, at a stated cost in routed
length, with no hard constraint broken. The kernel ranks 20 candidate placements of each
corpus board as the full solver does (rank correlation at least 0.9, a proposal). With every
power zero the output is item 46's. Nothing is reported as a measured temperature.

### 49. Place, route, verify: the loop over real copper, and width from current and copper weight

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#250` `92513140` + `#251` `cc77bd42`, Steps `T9`/`T10`):** Closed-loop place-route-solve-verify over real copper (including copper-weight-dependent width feedback and bounded deterministic convergence) merged in `src/place_route_loop.cpp` and wired into unified CLI in `#251`. Single-via parallel-stitching escalation follow-up sits in item 93.

**Why.** Copper is not known when parts are placed, and copper is where the heat goes. So the
placement-stage estimate has to be checked against the routed board and corrected. This is
also where Lee's last point is met: a high-current trace is wider on thin copper and may be
narrower on thick copper.

**Do.**
- **The loop**, a fixed number of rounds at most: place (items 46 to 48); route, with item
  17's widths and pours from item 44's design currents and the stackup's copper thickness;
  solve on the routed copper (item 45); compare with what placement predicted. Where a part's
  rise or a connection's copper is over its limit: widen that connection and route again, or
  add a penalty there and place again. Say which is tried first and why.
- **Width from current and copper.** Item 17 chooses the rule from current to width. Here the
  solver checks the result: every connection's copper against its design current at the
  thickness of the layer it is on.
- **One option runs all of it**, and ends with a report: what was placed, what was routed,
  what was checked, every assumption, and whatever was not met.
- The plugin (item 7) is not changed by this item.

**Output.** Changes placements and routes when placement is on.

**Tests.** A synthetic board whose first placement is over a limit once routed, and which the
loop corrects; one it cannot correct (it must say so, with a non-zero exit, and not loop for
ever); the same board with two copper weights, the thinner giving the wider traces; the same
result at 1 and N threads.

**Done when.** On multichannel_mixer under `missing`, and on at least one power board with
known currents (item 44's set): the loop ends with no hard constraint broken, no new DRC
violation and every connection's copper meeting its design current by the solver's check;
routed count, vias and length are given beside the designer's placement and beside item 46
without thermals. The two-copper-weight test shows widths following thickness. The report
says that every temperature is simulated. The time on Lee's PC is recorded. **"Optimum" is not
claimed:** the result is compared, not proved best.

### Phase M: routing research and validation

The placement experiment stays in the placement phase. Each routing experiment uses the existing native DRC, per-board connectivity and determinism gates. Measure search work separately from wall time.

### 50. Score whole nets and independent pad connections

**Status:** done 2026-12-13

Replay saved boards with fixed physical pad identities and separate denominators for DRC-clean complete nets and independent clean connections. Count a missing or timed-out session against both denominators and report its execution status separately. Retain the native per-board gates, opens, shorts, via count and wire length. Add CopperBench-style assertions for the intended edit, permitted copper changes and expected refusal.

**Done when.** Reconcile every score against KiCad pad groups on the 29 boards. Fixtures cover partial multi-pad nets, an ambiguous nested pad alias in both net orders, an unchanged neighbouring net and missing output. Publish false accepts and false refusals.

**Completed 2026-12-13.** Added `tools/connectivity_score.py` (fixed physical pad identities with deterministic duplicate-UUID and duplicate-`Ref-PadNum` handling, order-independent nested pad-alias resolution, separate denominators for DRC-clean complete nets and independent clean pad connections, explicit execution status counting missing/timed-out sessions as zero against both full denominators, per-net pad-group membership for item 52, and CopperBench-style assertions with `false_accept`/`false_refusal` tracking) and `tests/python/test_connectivity_score.py` (pure-Python and live KiCad tests covering all required fixtures). Reconciled all 29 boards against KiCad native pad groups and records `pc/0015` and `krt-boards/0008` with 0 discrepancies (1,673/2,419 DRC-clean complete nets and 6,435/7,523 independent clean connections across all 29 boards; 858/891 nets and 2,792/2,835 connections on the 8 demos; 815/1,528 nets and 3,643/4,688 connections on the 21 KRT boards; 0 new DRC violations). [29-board reconciliation and assertion summary](../bench/sweeps/2026-12-13_e1-net-pad-scoring/README.md).

[OmniRouting](https://www.omnieda.com/routing/) and [CopperBench](https://github.com/copperheadhq/copperbench)

### 51. Resume interrupted paired benchmark runs

**Status:** done 2026-12-13

Checkpoint each board and arm atomically. Key reuse on board, rules, DSN, executable, options, worker count, KiCad build and verification mode. Preserve incomplete attempts and rerun the full interrupted pair.

**Done when.** Interrupt between arms, restart, and compare the resulting ledger and sessions with an uninterrupted run. Changing a rule must invalidate the cached pair. Timing and determinism trials always execute fresh.

**Result (2026-12-13).** Added `tools/paired_bench.py` and `tests/python/test_paired_bench.py` (21 pure-Python cases, 97% line coverage of `tools/paired_bench.py`). Each board and arm is checkpointed atomically via same-directory temp file, `fsync` and `os.replace`, with pair checkpoints committed only after all arms finish. Interruption between arms leaves staging intact; restarting preserves the incomplete attempt under `incomplete/<board>/<attempt_id>/`, reuses completed earlier pairs, reruns the full interrupted pair cleanly, and reproduces the uninterrupted run's canonical ledger and committed session hashes. Pair reuse keys on all eight inputs (`.kicad_pcb` hash, `.kicad_pro`/`.kicad_dru`/derived/explicit rules hash, header-normalized `.dsn` hash, executable hash, normalized CLI options, worker count, KiCad build string and verification mode); changing any input archives the stale checkpoint under `invalidated/<board>/` with per-field reasons and reruns the full pair. `timing` and `determinism` modes unconditionally bypass checkpoints (`cache_policy: "always_fresh"`).

[Copperhead artifact workflow](https://copperhead.sh/blog/from-brief-to-gerbers/)

### 52. Explain changed connectivity at the affected pads

**Status:** done 2026-12-13

Merged in PR #159 (`fa83d77b`, Step E3): `tools/connectivity_diff.py` and `tests/python/test_connectivity_diff.py` (95% coverage).

Report newly split and joined native pad groups by net, layer and location. Link a changed group to the earliest observed differing pass, selected path and blocker when the trace supports it. Display per-layer congestion and via transitions. Keep design intent and accepted floor changes distinct from measured output.

**Done when.** Recover both gains and losses on an equal-total corpus comparison. A report leads to the native witnesses and distinguishes a proved blocker from an unobserved cause. Golden cases cover missing and ambiguous evidence.

[Physical review findings](https://docs.copperhead.sh/reference/schematic-legibility/) and [verification guardrails](https://docs.copperhead.sh/concepts/guardrails/)

### 53. Repair an open connection inside a witnessed neighbourhood

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#239` `90aaee99`, Step `C5`):** Witnessed-neighbourhood legal-approach and bounded multi-tree regional repair merged alongside item 14 in `src/router_repair.cpp`, with exclusive PC records [pc/0026](../bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json) and [krt-boards/0019](../bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json) at `0/29` new KiCad `10.0.9` DRC. Targeted `B.Cu` `GND` co-negotiation follow-up sits in item 94.

**Added 2026-11-29** ([LITERATURE.md, "TraceMaker, read as a source"](LITERATURE.md#tracemaker-read-as-a-source-2026-11-29)). Frozen and locked copper is an obstacle during the candidate's search, not a reason to discard it after. Skip a connection whose cause is structural (no path on the bare board, or a pin that fixed copper walls in) before generating candidates. Report the pins a kept candidate walls in.

Try a small deterministic set of legal approaches around the affected pads and actual blockers before a whole-net search. Include shifting an adjacent bend, a bounded pair reroute and a soft reservation for a future landing. Charge every discarded candidate to the same work allowance.

Try Waffle's local shove on a remaining open connection. Only copper created in the current proposal may move. Freeze pre-existing tracks, vias and out-of-scope nets. Verify geometry and connectivity before committing the move. On native reimport, require a recovered connection, preservation of every previously connected pad group and zero new DRC errors. Test a movable blocker beside an otherwise identical locked one. Record attempted shoves, verified recoveries and rollbacks separately from the router's own success count.

Check the effective width floor on every moved or inserted segment. Enabling shove in Waffle v2 gained one clean connection on interf_u. On OrangeCrab it gained 19 connections and added 23 track-width errors. Use video (1,439/1,458 clean in v2) and Tigard (289/290 clean in v1) as whole-board reference points for recovery experiments. Those runs do not isolate the contribution of shove. [Full comparison and controls](../bench/sweeps/2026-11-27_waffle-routing-quality/all29/README.md)

**Done when.** Generate the native-verified StickHub repair and reject its blocked companion. Record candidate generation, rejection reason, new connections per expansion and cost when none are recovered. Compare both arms on all 29 boards under existing gates.

[Copperhead drafting engine](https://docs.copperhead.sh/reference/schematic-drafting/)

### 54. Test on a held-out native KiCad corpus

**Status:** done 2026-12-13

Merged in PR #160 (`93732259`, Step E4): `tools/heldout_corpus.py`, `tests/python/test_heldout_corpus.py`, `bench/corpus/heldout/`, and `bench/sweeps/2026-12-13_e4-heldout-corpus/` (99% coverage, 17-board stratified corpus, 0 new DRC).

Select licensed PCBWorld samples stratified by density, layer count and pad access. Use the synthetic generators for controlled difficulty and reserve disjoint real boards for evaluation. Deduplicate geometries against both training/tuning boards and the existing suites. Consider OmniRouting data only after verifying availability and permissions.

**Done when.** Publish source revisions, checksums, rules, strata and exclusions. On frozen placements, reproduce whole-board clean pass, partial clean connectivity, vias, wire length, missing outputs and work. Preserve the 8-demo and 21-KRT gates.

[PCBWorld](https://arxiv.org/abs/2607.05915) and [OmniRouting data card](https://huggingface.co/datasets/OmniEDA/OmniRouting)

### 55. Test directional escape lanes and ordered bus fan-outs

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#223` `5a6b2f42`, Step `R6`):** Opt-in directional escape lanes and ordered bus fan-outs (`--escape-lanes`) merged in `src/router_escape.cpp` with synthetic BGA/connector/backplane tests and unchanged default routing. Pairing with partial-span/micro-vias and negotiable escape corridors sits in item 94.

On a regular BGA or connector region, generate candidate lanes with directional layers, explicit via sites and ordered bus exits. Include an irregular control and a large parameterized backplane. Respect permitted via spans and return-plane information. Leave ordinary routing available outside the region.

**Done when.** Compare escaped pads, inversions, vias, DRC, route length and expansions against the existing planner. A separate arm may choose a channel topology before embedding traces on the grid; score the via cost as well as success on dense boards. Score all 29 boards and both stress cases separately; measure any speed claim on the PC. Record the speed/via trade even when the fast variant loses.

[OrthoRoute](https://github.com/bbenchoff/OrthoRoute), [bus routing notes](https://x.com/0x50484244/status/2110189303418769839) and [tscircuit comparison](https://x.com/seveibar/status/2109061224436736442)

### 56. Carry pair and stackup intent through native KiCad I/O

**Status:** done 2026-12-13

Implemented in `include/kr/kicad_pcb.hpp`, `src/kicad_pcb.cpp`, and `tests/test_kicad_pcb.cpp`: lossless byte-span `.kicad_pcb` reader/writer (byte-identical on unmodified save and preserving unrelated bytes verbatim across segment, via, and property edits), physical stackup extraction (copper layers, single- and multi-ply `addsublayer` dielectrics, solder mask, and explicit `missing_fields`), `.kicad_pro` and `.kicad_dru` floor-only rule resolution (reproducing the Waffle 0.15 mm preference vs 0.20 mm board minimum floor and strict/hard-limit conflict refusals), and the read-only routed-pair inspector for item 58 (deterministic source-to-load copper tracing, via barrel and transition checks, filled reference-zone gap detection, and span-level electrical-model readiness refusals while keeping geometry intact when dielectric/stackup data is absent). Cross-checked against KiCad 10.0.8 (`pcbnew` and `kicad-cli pcb drc`) on synthetic and corpus boards; ordinary DSN/SES routing is untouched.

Implement the part of K1 needed by differential pairs: explicit P/N identities, endpoints, widths and gaps, stackup, reference layers, permitted transitions and available package delay or length. Preserve unrelated board content on read/write. Represent missing data and explicit user budgets.

Give item 58 a read-only view of a declared pair on an already-routed board, including hand-routed copper. Follow each leg from its source pad to its load. Retain the track geometry, layer, via spans and filled reference copper along that path. Carry the differential impedance target and tolerance, skew and uncoupled-length limits, and edge rate where supplied. Identify the span and missing input when the electrical model cannot be evaluated there.

Resolve a pair's preferred width and gap against the applicable board, net-class, layer and custom-rule floors. Record the effective values and their source before search. Reproduce the Waffle import case where a 0.15 mm pair preference meets a 0.20 mm board minimum. Verify both legs meet the floor, or report the incompatible hard limits before proposing copper.

**Done when.** Round-trip native fixtures and cross-check pin, layer and rule identities in KiCad. Refuse an unsupported or ambiguous electrical estimate with a specific reason. Keep ordinary DSN/SES routing available.

On a hand-routed fixture, check the two paths against their KiCad pads, tracks and vias, including a crossing of a gap in the reference fill. Reading the fixture for inspection leaves the board byte-identical. Removing its dielectric data preserves the located copper geometry and records which model input is missing.

[KRT parity decisions](KRT_PARITY.md#differential-pairs) · [Measured effect of the pair-width floor](../bench/sweeps/2026-11-27_waffle-routing-quality/README.md#what-pair-intent-changed)

### 57. Route coupled differential pairs and paired vias

**Status:** done 2026-12-13

Merged in PR #158 (`3431770a`, Step D2): `include/kr/diff_pair_router.hpp`, `src/diff_pair_router.cpp`, and `tests/test_diff_pair_router.cpp` (joint + lead-and-follow coupled search, atomic pair rip-up, 0 new KiCad DRC).

**Added 2026-11-29** ([LITERATURE.md, "TraceMaker, read as a source"](LITERATURE.md#tracemaker-read-as-a-source-2026-11-29)). When repair rips up one leg of a pair, it rips up both or neither.

Route both members together through pin escapes, bends and legal layer changes. Check polarity, via span, return-path provision where known, pair gap and endpoints. Preserve coupled geometry across subsequent repairs.

Compare the joint search with Waffle's lead-and-follow approach on the same declared pair. Route the first leg, guide its mate along a band at the required centreline pitch, and retry or roll back both legs together. On the four-layer CSI fixture, compare ordinary-net routing and both pair strategies at the same 0.20 mm width and gap. On the final native copper, measure the fraction of each leg parallel within the gap tolerance, its longest uncoupled run, signed skew and via transitions. A paired-via escape and an impossible gap test whether the approach preserves both endpoints and respects hard limits.

**Done when.** Native reimport verifies correct P/N pad groups, gap, connectivity and zero new DRC on positive and impossible fixtures. Verify the actual pair definitions on lvds_converter_dualclk and qfn_diffpair_escape before using them. Check determinism and the protected corpus.

[HyperRoute pair requirements](KRT_PARITY.md#differential-pairs)

### 58. Report differential delay and signed skew

**Status:** done 2026-12-13

Merged in PR #170 (`96271a92`, Step D3): `include/kr/diff_pair_inspector.hpp`, `src/diff_pair_inspector.cpp`, `--inspect-diff-pair`, and `tests/test_diff_pair_inspector.cpp` (read-only signed skew, impedance, return-via and calibration inspector).

Use routed segment lengths, per-layer propagation and available via and package delay. Track signed mismatch along the pair, including cancellation at opposing bends. Show the user’s edge rate, skew budget, model assumptions and uncertainty.

Expose a read-only CLI inspector for one declared pair on existing copper. Report each leg’s copper length, signed end-to-end mismatch (P minus N), peak local mismatch with its sign and location, and the length and location of uncoupled runs. Where item 56 supplies the inputs, report delay skew, estimated differential impedance along the route against its target band, gaps in reference copper and layer changes missing a nearby return via. Give each check its own result, including the reason for an unavailable estimate. Treat edge-rate-dependent crosstalk screening as a later extension.

Write versioned JSON with explicit units. Identify each finding and impedance sample by leg, layer, board coordinates and distance from its source pad. A future **Analyse selected pair** action in the KiCad IPC plugin can use this report to draw the pair table and impedance plot, and highlight the corresponding copper when a user selects a finding.

**Done when.** On a fixture with two opposite bends, the CLI reports near-zero final mismatch and locates the signed peak at the first bend. With the stackup removed, it returns the same geometric findings and explains why delay and impedance are unavailable. Cover unequal launches and an in-budget pair, and distinguish an estimated delay from a calibrated one. On a pair that passes its uncoupled-length limit but leaves its impedance band, verify both results independently and use the reported coordinates to identify the offending span on the board.

[Differential-pair study](https://copperhead.sh/research/diffpair-meanders/) · [Waffle EDA signal-integrity inspector](https://github.com/YutingXu/waffle-eda/blob/802b78717001aceebf57bb218be16cc035b008c9/app/analysis/si.js) · [Declared-pair measurements](../bench/sweeps/2026-11-27_waffle-routing-quality/README.md#what-pair-intent-changed) · [All 29 boards and pass controls](../bench/sweeps/2026-11-27_waffle-routing-quality/all29/README.md)

### 59. Validate meander geometries with offline field solutions

**Status:** done 2026-12-13

Merged in PR #163 (`033a9a8c`, Step D4): `tools/meander_validation.py`, `tests/python/test_meander_validation.py`, and `bench/sweeps/2026-12-13_d4-meander-validation/` (30 Copperhead `.s4p` files + independent stackup, Roache GCI uncertainty, hardware-claim withholding).

Use the published geometry, four-port data and solver inputs for broad, sparse, dense, remote and untuned cases. Check mesh convergence, reciprocity, passivity, mode conversion, differential return loss, impedance and edge-rate-dependent delay. Add an independent stackup and via/launch cases.

FieldCraft is a candidate for an independent offline check once it can solve a driven PCB
pair and return four-port S-parameters. Its 0.9.0 cavity example gives resonant frequencies
and wall losses. Version 0.9.1 can describe a driven sweep and waveguide ports, but cannot
run that sweep. When a release supports the PCB case, start with the published straight pair
as a control. Match the stackup, port references and frequency sweep, then check whether
FieldCraft reproduces the published meander ranking within the reported uncertainty before
using its results to guide item 60.
[FieldCraft driven-sweep support in 0.9.1](https://github.com/tangency-labs/fieldcraft/pull/1193)

**Done when.** Reproduce the published geometry ranking and its numerical uncertainty before fitting a cheap selection model. Withhold hardware accuracy claims until de-embedded coupon measurements support them. Keep solver work outside A*.

[Study files and results](https://github.com/copperheadhq/copperhead-research/tree/main/diffpair-meanders)

### 60. Tune skew locally against impedance and area budgets

**Status:** done 2026-12-13

Merged in PR #173 (`1342d1ca`, Step D5): `include/kr/diff_pair_tuner.hpp`, `src/diff_pair_tuner.cpp`, and `tests/test_diff_pair_tuner.cpp` (in-budget guard, local sparse vs broad trombone selection grounded in D3/D4, locked-span cleanup preservation, 0 new KiCad DRC).

Try no change, local sparse excursions and a broad trombone on the earlier-arriving member. Use dense and remote corrections as controls. Choose a legal shape meeting the specified skew and impedance limits within available area; preserve it through cleanup.

**Done when.** Leave in-budget pairs untouched. Demonstrate when sparse tuning meets the same budget in less area and when only the broad shape meets skew. Check final reimport, uncertainty, mode conversion, native DRC, deterministic sessions and the 29-board regression suite.

[Copperhead meander paper](https://copperhead.sh/research/diffpair-meanders.pdf)

### 61. Score placement alternatives by actually routing them

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#238` `cd9c75dd`, Step `T8`):** Zero-SWIG route-scored placement evaluator merged in `tools/placement_eval.py` (with LED orientation and reference-free block-vs-flat evaluation). Zone/keepout polygon forwarding follow-up sits in item 89.

Use licensed OmniLayout-style placement cases to compare proxy wire length and congestion with achieved routing. Freeze schematic, outline, rules and allowed component moves. Keep fixed-placement router trials as controls.

Start with a synthetic LED matrix that has one open data connection. Keep the other
footprints fixed, try each permitted orientation of one unlocked LED and reroute only its
affected nets. Compare with the same reroute at the original orientation. Offer the rotation
if KiCad confirms the missing connection closes, every previously connected pad group stays
connected and no new DRC violation appears. Repeat with the LED locked and check it stays put.
Record the footprint, angle and affected pads beside the fixed-placement control.
[HeyPCB's LED matrix example](https://heypcb.ai/blog/your-agent-can-now-build-hardware)

Also run a reference-free A/B comparing functional-block-guided placement (item 46's optional
floorplan input, and item 47's inferred blocks once landed) against flat placement on
multi-block or mixed-signal boards. Derive block membership and region intent strictly from
the schematic/netlist or an independent brief without reading movable parts' original
coordinates, then score both placements by full routing and KiCad DRC alongside domain
separation.

**Done when.** For each placement, publish moved parts, clean net and pad scores, vias, lengths and routing work. Distinguish gains from placement changes from gains at fixed placement and report cases where the proxy ranks them incorrectly. Record the block-guided against flat placement comparison under the same reference-free protocol.

[OmniLayout](https://www.omnieda.com/)

### 62. Verify board explanations and schematic intent against native facts

**Status:** done 2026-12-14

Merged in PR #172 (`508446d4`, Step P3): `kicad_plugin/hyperroute_ipc/pad_explain.py`, `tools/board_fact_verify.py`, and `tests/python/test_pad_explain.py` (selected-pad "Why is this open?", portable path-free findings, stale-board detection, native-fact verification).

Use PCB-Bench-style image questions for layer and location, PCB-QA-style questions for connectivity and component identity, and HWE-Bench-style upstream schematic cases for electrical intent. Give each question an independent expected answer or refusal. Anchor any inferred intent to an authoritative netlist; plain-language explanations cannot override native rules.

After the route preview, let a designer select an open pad in KiCad and ask **Why is this open?**
Use the existing unrouted report to show the attempted connection, the observed blocker and
its location. Say when the search found no blocker or the report does not cover the selected
pad. Let another designer open the same finding from a saved report. Record the board revision,
net, pad, copper layer and coordinates needed to return to that spot.
[HeyPCB's pinned questions](https://heypcb.ai/comment) and [shared viewport demonstration](https://x.com/heypcbai/status/2103923590836179406)

**Done when.** Produce replayable positive and negative cases including conflicting labels, missing reference planes and a visually plausible disconnected route. Score identity and factual correctness separately from routing quality.
Select two open pads on the same net with different causes and check each answer against its
own report entry. Reopen a shared finding on a second copy of the same board and verify the
selected pad, layer and location. Detect a stale board revision before highlighting a finding.

[PCB-Bench](https://github.com/digailab/PCB-Bench), [PCB-QA](https://arxiv.org/abs/2606.23704) and [HWE-Bench](https://arxiv.org/abs/2603.18102)

### 63. Preview a route in KiCad before applying it

**Status:** done 2026-12-13

Merged in PR #162 (`e12416c5`, Step P2): `kicad_plugin/hyperroute_ipc/route_preview.py`, `hr_bridge.py` `preview`, `hr_core.py`/`hr_ui.py` preview flow, and `tests/python/test_route_preview.py` (copy-based preview with zone refill, DRC/pad-group diff, stale-board Apply guard, single undo).

For each routing action in the IPC plugin, let the designer inspect the proposed tracks and
vias on a copy of the current editor board, including unsaved edits. Show the copper before
and after, track and via counts, and KiCad's open connections and DRC findings. Refill zones
on both comparison copies under the same project rules. Use item 52 to list joined and split
pad groups by net even when the total is unchanged. Selecting a row highlights the affected
pads on the preview. List new DRC violations separately from those already on the board.
[HeyPCB's KiCad route preview](https://heypcb.ai/kicad)

In the preview, let the designer select a net and overlay its proposed copper on the original.
Distinguish added, moved and removed tracks and vias, and highlight each new DRC finding at
its board location. Compare both the recovered connections and the width errors in the
[Waffle shove controls](../bench/sweeps/2026-11-27_waffle-routing-quality/all29/README.md#four-waffle-v2-controls).

**Apply** commits exactly the reviewed copper in one KiCad undo step. Recheck the live board
and rules at Apply, including edits made while the preview was open. **Discard** closes the
preview without editing or saving the board. If verification fails, a new DRC violation
appears or the preview is stale, explain why the proposal cannot be applied.

**Done when.** On a fixture where one connection closes and another opens, the preview
shows both nets and selects the right pads despite equal totals. Cover a zone-dependent
connection, an existing violation and a newly introduced one. In KiCad, verify Discard
preserves unsaved edits, editing after preview invalidates Apply, and applying a clean
candidate then undoing it once restores the original copper.

### 64. Wide-batch CPU routing and parallel rip-up repair

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#254` `70dd1357`, Step `S8`):** Promoted `--wide-batch` to default and added `--no-wide-batch` fallback, recording exclusive-slot PC baselines [pc/0023](../bench/history/pc/0023_2026-12-16_step-s8-promote-wide-batch-to-default-on-windows_9e2ee24.json) (**`2,783/2,835` in `104.30 s`**, `2.46×` faster than `pc/0022`) and [krt-boards/0016](../bench/history/krt-boards/0016_2026-12-16_step-s8-promote-wide-batch-to-default-on-krt-boards_9e2ee24.json) (**`3,892/4,688` in `221.32 s`**, `2.55×` faster than `krt-boards/0015`) with **`0/29` new KiCad `10.0.9` DRC**, `100%` `1t == Nt` determinism, and updated `BASELINES`, `FULL_BASELINES`, and golden hashes.

**Progress (2026-12-15): Steps S5 (#184), S6 (#146), S7 (#191), MC2 (#190/#194), and MC3 (#193/#196) are all complete, and Lee approved Step S8 (`--wide-batch` default promotion) on 2026-12-15!**
With Step S7's cutout edge-clearance fix and routed-floor recovery
([evidence](../bench/sweeps/2026-12-14_s7-wide-batch-drc-floors/README.md)), Step MC2's parallel
`layer-change reroute` ([evidence](../bench/sweeps/2026-12-14_mc2-s7-mc3-m2-qualification/README.md)),
and hybrid Step MC3's `32×32` tile-paged scratch
([evidence](../bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md)), `--wide-batch`
at default `--max-scratch-mb 2048` now hits **`4.40×` on `video`** (`64.43 s` at 16w vs `283.39 s`
default; `66.03 s` vs `93.01 s` `4w` flat in #196), **`0/29` new KiCad 10.0.8 DRC violations**,
**`100%` `1t == 8t == 16t == 32t` determinism**, and **`7/8` demos at or above default**
(`2,792/2,835`, `-33` vias; `6,599/7,523` across all 29 boards, `-105` vias), with the signed 9-board
remaining trade list accepted by Lee (`video -9`, `orangecrab_ext_pll -16`, `glasgow_revC -6`,
`haasoscope_pro_max_test -6`, `fb_t2q_pairs2 -5`, `ulx3s -4`, `fb_t2q_human -3`, `fb_t2q_fresh -1`,
`fb_t2q_pairs -1`). Step `S8` moves to `open` implementation in Wave 1 (promote `--wide-batch` to
default, update `BASELINES`, `FULL_BASELINES`, golden hashes, and both PC records, closing item 64).

**Why.** Item 19's GPU spike showed that relaxing bit-identical sequential net ordering unlocks
60–130+ independent nets per wave while keeping thread-count-independent, cross-OS byte-identical
determinism. On StudyPC (16-core / 32-thread Ryzen 9 9950X3D2, `--large-pages`), the wide-batch
CPU prototype routed `video` in **34.35 s [33.65–36.75]** (`3.77×` vs `129.40 s [129.03–135.21]`
scalar; negotiation `15.43 s` = `5.46×`, second chance `5.40 s` = `4.40×`, `1,352/1,458` `+5`,
`0` new KiCad 10.0.8 DRC) and all 29 boards in **165.14 s** vs `554.85 s` (`3.36×`, `+81` net
connections, 87/87 deterministic StudyPC trials, `0` new StudyPC Windows KiCad 10.0.8 DRC
violations on all 29/29 boards). Follow-up instrumentation of `endgame` and `repair` further
established that `94.9%` of `video` `endgame` is accepted single-pass A* (so `settle_conflicts`
stays sequential), while `75.3%–100%` of `repair` (`~51 s` across 29 boards) is failed single-net
A* attempts (`7.1×` oracle speedup and `+3` connections on the four heaviest repair boards).

**Do.**
- Productize the zero-memory own-stamp subtraction (`kFlagOwnExact`/`kFlagOwnMargin` in
  `NodeRec::flags`, `SiteRec::own_stamp`), true Jacobi `K=4` hash-partitioned negotiation waves
  with wave-0 power-net co-scheduling (`CO_POWER=4`) and small-tail fallback (`MIN_NETS=16`),
  batched `second_chance` with parallel reverse-clearance `forbid_retries`, and batched `cleanup`
  behind `--wide-batch` (`RouterOptions::wide_batch`, opt-in first so existing defaults and gates
  remain byte-identical until StudyPC benchmark records and baselines land).
- Add parallel CPU rip-up repair (building on the repair oracle finding that `75–100%` of repair
  attempts fail without mutating the board) with deterministic commit order and `0` new DRC.
- Measure interleaved StudyPC timings across all 29 boards (8 demos + 21 KRT), verify fresh KiCad
  10.0.8 DRC (`0` new violations) and thread-count determinism, and resolve whether `--wide-batch`
  becomes the default with updated PC benchmark records and gate baselines.

**Tests.** Multi-net synthetic boards verifying `copper_connected()`, zero verifier violations,
and byte-identical output across `1` vs `4` threads under `--wide-batch`, plus `check_options.py`
and `test_briefs.py`.

**Done when.** `--wide-batch` is merged with tests and passing CI, and StudyPC interleaved
measurements confirm ≥ 3× faster `video` and faster 29-board total with zero new KiCad 10.0.8 DRC
violations and thread-count-independent determinism.

### Phase N: added on 2026-12-13: KRT feature parity (decision K4)

Eight items (65 to 72), turning the remaining features of [KRT_PARITY.md](KRT_PARITY.md) into
costed plan items (Step K3 / decision K4 / decision 34), grounded in Step K1's cause ledger
(PR #154 against
[krt-boards/0008](../bench/history/krt-boards/0008_2026-12-13_pr-112-item-40-check-agreement-on-krt-boards_1e6664f.json):
3,643/4,688 routed, 1,045 open, 0 new DRC). **Nothing in items 65 to 72 is built, routed or
timed.** They sit in step 9 of the order of work: after speed, completeness, v0.2 and items 55–60,
and before placement with thermals (decision 40).

Every item in Phase N holds to the same standing bars, written once here and not repeated:
- **Zero new KiCad 10.0.8 DRC violations on every benchmark board** (all 8 demos and all 21 KRT
  boards; any board whose rules are stepped down under an explicit opt-in fab floor is graded and
  disclosed separately).
- **Deterministic output across machines, operating systems and thread counts.** Budgets are
  counted in A* expansions or fixed iteration counts, never wall seconds; tie-breaks use fixed node
  or net indices; `-ffp-contract=off` stays.
- **Byte-identical default DSN/SES routing when new native or opt-in flags are off.** Ordinary
  DSN/SES routing and existing CI gates keep working unchanged.
- **All speed claims are measured on Lee's PC** across all 29 boards (at least three interleaved
  runs per arm, median and range per board).
- **Router tests check `copper_connected()` as well as the verifier**, every new CLI option is
  documented (`tools/check_options.py`), every new source file is named in
  [ARCHITECTURE.md](ARCHITECTURE.md), and line coverage stays ≥ 90% in `src`/`include` and
  ≥ 80% in `tools`/`kicad_plugin`.

### 65. Full native `.kicad_pcb`, `.kicad_pro` and `.kicad_dru` board I/O

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#210` `c1a0c8af`, `#217` `134dafe5`, and `#231` `2bbd17b9`):** Shipped native KiCad 10 `(zone ...)` I/O (`#210`), existing-copper load normalization, `NetScopeFilter`, and edge-pad outline keepout windows (`#217`), and 29-board lossless `.kicad_pcb` round-trip verification with KiCad DRC parity and native-vs-DSN diagnostic (`#231`). Follow-ups for native `(arc ...)` copper parsing and `--protect-nets` CLI wiring sit in items 90 and 91.

**Priority update (2026-12-15):** The native `(zone ...)` read/write slice of item 65 is pulled forward into **Wave 1** to unblock Automatic Power Planes (items `17` and `68`, Step `W6`). Clean-room enhancements audited from `parisxmas/fastroute` folded into **Do**: existing-copper load normalization (sub-micron off-center trace-end snapping, hand-drawn T-joint splitting, and closed-ring walk guard) and edge-connector / castellated-pad outline keepout windows.

**Why.** Decision K1 ("a `.kicad_pcb` reader and writer sounds more flexible" than routing
everything through the IPC plugin). Item 56 builds the first slice of native I/O for differential
pairs and stackup metadata; the remaining KRT parity features (partial-span vias, full custom
rules, rule areas, exact-shape solder-mask openings, user-layer drawings, native pours, KiCad
locks, KiCad groups, pad-to-die lengths, net patterns/exclusions and pin/target swaps) all need
facts a Specctra DSN cannot carry and outputs a Specctra SES cannot return. Inspecting
[bench/corpus/krt](../bench/corpus/krt/README.md) shows three KiCad schema generations already in
the suite (`20211014` on `fb_t2q_human`, `20241229` on `flat_hierarchy`, `haasoscope_pro_max_test`
and `sonde_u`, and `20260206` on the remaining 17 boards), six `.kicad_pro` files, eleven explicit
`(stackup ...)` tables, six boards with rule areas (`(keepout ...)`), and native footprint
structures that DSN export loses — including `glasgow_revC`'s physically overlapping USB-C pads
(`J1` `A4`/`B9` and `A9`/`B4`, the single router-vs-KiCad count mismatch in K1) and the footprint
copper-graphic overlaps behind K1's 3 `no-terminal` opens on `esp_prog` (`U2-2`, its sole open
connection) and `watchy` (`AE1-1`/`AE1-2`).

**Do.**
- Extend item 56's single native `.kicad_pcb` parser and writer (no second parser; item 42 later
  adds placement-specific fields on top of this) to cover KiCad 6, 8, 9 and 10 board files:
  general tracks, arcs, vias (including span/type flags), zones/pours, rule areas/keepouts,
  footprints and pads (duplicate pad numbers without DSN `@N` mangling, overlapping same-net pads,
  footprint copper graphics with pad/net ownership, pad-to-die `(die_length ...)`), solder-mask
  openings, user-layer drawings/polygons (`User.*`), KiCad `(locked ...)` flags on tracks/vias/
  footprints, and `(group ...)` memberships.
- Read `.kicad_pro` (net classes, board minimums, via sizes, tuning profiles) and raw `.kicad_dru`
  custom-rule ASTs natively alongside `.kicad_pcb` without requiring `pcbnew` or `kicad-cli`.
- Preserve every unrecognised s-expression, UUID, silkscreen object (including `ulx3s`'s
  licence-protected top-silkscreen logotypes), formatting block and metadata node verbatim on
  write-back.
- Add native CLI input/output flags beside `--input`/`--output` (keeping DSN/SES unchanged), plus
  KRT run-scope controls: glob/regex net patterns with exclusions, `--only-groups` (KiCad groups,
  schematic sheets, name prefixes), and automatic protection of KiCad-locked copper and explicitly
  protected nets (`--protect-nets`).
- Add a native-vs-DSN equivalence diagnostic mode so every pad, net, rule and existing track on
  the 29 boards can be cross-checked against KiCad's own DSN export.
- Normalize imported existing copper cleanly on load (clean-room audit, 2026-12-15): snap sub-micron
  off-center trace ends to pad centers within manufacturing tolerance, split hand-drawn T-joints
  into explicit vertices, guard existing-copper component walks against closed rings, and recognize
  edge-connector / castellated-pad outline keepout windows without false edge-clearance blocks.

**Representative boards.** `fb_t2q_human` (`20211014`, locks + `.kicad_pro`), `haasoscope_pro_max_test`
(`20241229`, 10L stackup), `flat_hierarchy` (`20241229`, pour zone + teardrop + `.kicad_pro`),
`glasgow_revC` (`20260206`, 4L + rule area + locks + overlapping `J1` pads + `.kicad_pro`),
`orangecrab_ext_pll` (`20260206`, 6L + rule area), `ulx3s` (`20260206`, 4L + stackup + rule area
+ protected silkscreen), `esp_prog` (`U2-2` copper-graphic tab), `watchy` (`AE1` meander antenna),
plus all 8 KiCad demos.

**Output.** Default DSN/SES routing is byte-identical. Native I/O writes valid `.kicad_pcb` files
with untouched non-routed sections.

**Tests.** Round-trip read/write tests across KiCad schema versions `20211014`, `20241229` and
`20260206` preserving unknown tokens; locked-track/protected-net immutability; net-pattern
include/exclude and group scoping; overlapping same-net pad deduplication (`glasgow_revC` fixture)
and footprint copper-graphic ownership (`esp_prog`/`watchy` fixture); fuzz corpus seeds for the
native s-expression parser; `tools/check_options.py`.

**Cost / effort estimate.** Large (2–3 PRs: reader/AST preservation + `.kicad_pro`/`.kicad_dru`
loading, writer + native CLI/scope/locks, 29-board KiCad round-trip reconciliation). Key risk:
subtle KiCad 6–10 s-expression dialect differences (e.g. `(locked yes)` vs bare `locked`, zone
fill blocks, pad transforms) silently dropping copper or altering KiCad DRC counts on re-open.

**Done when.** All 29 benchmark boards (8 demos + 21 KRT boards) round-trip natively through the
reader and writer with zero routing edits and reopen in KiCad 10.0.8 with identical DRC and
unconnected counts, unchanged `ulx3s` silkscreen, locked tracks/protected nets respected, native
vs DSN pad/net parity verified (accounting for `glasgow_revC`'s overlapping `J1` pads and
`esp_prog`/`watchy` footprint graphics), and DSN/SES sessions byte-identical.

### 66. Blind, buried and micro-via spans, via-in-pad and drill-pair rules

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#218` `da91e283`, `#246` `f14cf8ed`, and `#251` `cc77bd42`):** Shipped blind, buried, micro-via and via-in-pad span model, rules, and span-aware verifier (`#218`), span-aware routing and native KiCad write-back (`#246`), and unified CLI plumbing (`#251`), keeping default through-via sessions bit-identical. Standalone `--via-span` CLI exposure sits in item 91.

**Why.** HyperRoute supports through vias only ([KRT_PARITY.md](KRT_PARITY.md), "Routing engine").
In Step K1's cause ledger (PR #154), **`boxed-in` static escape failure is the #1 KRT cause:
666 of 1,045 opens (63.7%), of which 633 (95.0%) are interior BGA balls** on four multi-layer
boards — `haasoscope_pro_max_test` (234, 10L), `ulx3s` (213, 4L), `orangecrab_ext_pll` (128, 6L)
and `glasgow_revC` (58 of 85, 4L) — where through-hole 600/300 µm vias block every copper layer
and leave no static escape path. Partial-span blind, buried and micro-vias (plus via-in-pad where
the stackup and rules allow) free inner and opposite-side layers for routing beneath dense ball
arrays and high-speed components.

**Do.**
- Extend `Board` (`include/kr/board.hpp`), native I/O (item 65) and CLI (`--via-span`, per-net
  via-type assignments) to represent allowed drill pairs / layer spans (through, blind, buried,
  micro-via), micro-via stacking vs staggering limits, via-in-pad permission per pad/footprint/net
  class, and optional backdrill / maximum stub-span metadata where declared.
- Make grid occupancy, static clearance stamping (`src/router_grid.cpp`), A* layer transitions
  (`src/router_search.cpp`), conflict counting and `verify.cpp` span-aware: a partial-span via
  stamps copper and hole clearances only on the layers its barrel and annular rings span, never
  blocking unobstructed layers outside that span.
- Enforce exact hole-to-hole (including same-span vs overlapping-span vs disjoint-span drills),
  pad-to-hole, stacked-micro-via alignment and via-in-pad rules in both search and `verify.cpp`,
  keeping forward and reverse tests in exact agreement (`self_check`).
- Support paired partial-span vias for item 57's differential pairs and write native KiCad
  `(via blind ...)` / `(via micro ...)` records via item 65.

**Representative boards.** `haasoscope_pro_max_test` (10L, 2 BGAs, 234 BGA `boxed-in`),
`orangecrab_ext_pll` (6L, 2 BGAs, 128 BGA `boxed-in`), `rp2350_fpga_eensy_prePlane` (6L),
`ulx3s` (4L, BGA, 213 BGA `boxed-in`), `glasgow_revC` (4L, BGA, 58 BGA `boxed-in`),
`qfn_csi_underpad_diff` (4L), plus synthetic 4L/6L/10L blind/buried/micro-via, stacked-vs-staggered
and via-in-pad fixtures.

**Output.** Unchanged on boards that declare only through vias (all 8 demos and default 29-board
runs remain byte-identical). Changes output when partial-span vias or `--via-span` are enabled.

**Tests.** Synthetic 4L/6L/10L boards verifying routing beneath a blind via on an unobstructed
opposite layer, stacked vs staggered micro-via enforcement, overlapping-span vs disjoint-span
drill clearance boundary tests (like Step R5), via-in-pad acceptance and refusal when forbidden,
`copper_connected()` with span-limited vias, `self_check` forward/reverse agreement, KiCad 10.0.8
native DRC round-trip, and 1-vs-N thread determinism.

**Cost / effort estimate.** Large (2–3 PRs: board/verifier/span occupancy model, A* span
transitions + via-in-pad + `self_check`, native KiCad write-back + multi-layer BGA verification).
Key risk: span-aware 2D/3D occupancy maps expanding memory or regressing A* hot-path speed on
through-via-only boards (must keep a zero-overhead fast path when all vias are through).

**Done when.** Synthetic 4L/6L/10L blind, buried, micro-via and via-in-pad fixtures route and
pass KiCad 10.0.8 DRC with zero new violations and deterministic output across thread counts;
when enabled on `haasoscope_pro_max_test` and `orangecrab_ext_pll` (under declared multi-layer
via spans), interior BGA `boxed-in` opens drop with zero new DRC; default through-via sessions on
all 29 boards stay byte-identical with no resolved PC slowdown.

### 67. Full KiCad `.kicad_dru` custom rules, rule areas, keepouts and recovery ladder

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#214` `3ba1acdc` and `#249` `6d706696`):** Shipped unified KiCad `.kicad_dru` precedence resolver, spatial keepouts, per-layer/net policies, Kelvin star-point routing, and opt-in disclosed fab-tier escalation ladder (`src/dru_rules.cpp`) integrated into router and CLI (`#249`), keeping strict-sizes default runs bit-identical.

**Why.** Today `.kicad_dru` custom rules enter only as global tightening floors, per-layer
widths/clearances and rule-area-scoped rules are missing, solder-mask openings rely on bounding
boxes injected by `tools/kicad_roundtrip.py` (leaving direct/native inputs exposed to mask
bridges as recorded on `StickHub` and earlier `ulx3s` runs), and the router has no per-layer cost
multiplier, per-net layer restriction, `--keep-away`, Kelvin sense star-point rule or disclosed
recovery ladder ([KRT_PARITY.md](KRT_PARITY.md), "Routing engine" and "Rules and
manufacturability"). In Step K1's cause ledger (PR #154), **199 opens (19.0%) are grid/pad
`no-terminal` failures** across five boards with no `.kicad_pro` (`rp2350_fpga_eensy_prePlane` 64,
`haasoscope_pro_max_test` 47, `orangecrab_ext_pll` 33, `watchy` 32, `tigard` 23), **80 (7.7%) are
`fine-pitch` opens** (`orangecrab_ext_pll` 45, `glasgow_revC` 25, `haasoscope_pro_max_test` 5,
`rp2350_fpga_eensy_prePlane` 5), and **3 (0.3%) are footprint copper-graphic `no-terminal` opens**
(`watchy` 2, `esp_prog` 1).

**Do.**
- Build a unified rule resolver in KiCad's exact precedence order: pad overrides → net classes →
  `.kicad_dru` custom rules (including `layer`, `withinArea` / rule-area conditions, net-to-net
  and via-span constraints) → board minimums, with per-layer widths and clearances enforced in
  both A* and `verify.cpp`.
- Add per-layer routing cost multipliers (to keep signals off plane layers), per-net allowed-layer
  restrictions (also covering TopoR gap 11), `--keep-away` between net groups (as soft cost or
  hard clearance rule), and Kelvin sense star-point routing for KiCad groups named `sense:REF.PAD`
  (joining sense branches only at the star pad).
- Enforce exact-shape keepouts natively (from item 65): solder-mask openings by polygon/arc
  geometry rather than bounding boxes, user-layer keepout polygons, mounting-hole clearance rings
  and ball-array keepout zones.
- Implement KRT's opt-in recovery ladder while keeping `--strict-sizes` (strict board rules, zero
  silent narrowing) as the immutable default: (1) local finer-grid window retry for boxed-in and
  `no-terminal` pads (complementing Step R4's off-grid pad-contact interval), (2) tapered channel
  neck-down past bottlenecks, and (3) opt-in declared manufacturing floors / fab tiers
  (`--fab-tier` / `--fab-overrides` + `--escalation`) that disclose every stepped-down net in the
  report and optionally write accepted sizes back to `.kicad_pro` only when explicitly asked.
- Fold in clean-room rule and neck-down controls audited from `parisxmas/fastroute` (2026-12-15):
  native `.kicad_dru` `hole_clearance` and netless-pad clearance keepouts, `--no-neckdown-classes`
  (preventing automatic neck-down on impedance-controlled or high-current classes), and a
  diff-pair hold-then-release fallback when strict coupled routing stalls.

**Representative boards.** `glasgow_revC`, `orangecrab_ext_pll`, `rp2350_fpga_eensy_prePlane`,
`tigard`, `ulx3s`, `watchy` (the six KRT boards with native rule areas/keepouts),
`haasoscope_pro_max_test` (with those boards together holding all 199 grid `no-terminal` and 80
`fine-pitch` opens), `esp_prog`, `StickHub` (solder-mask openings), plus synthetic `.kicad_dru`
rule-corpus boards (`interf_u-rules`, `StickHub-rules`, area/layer rule and Kelvin-sense fixtures).

**Output.** Default strict-rules DSN/SES runs remain byte-identical; native rule-area, per-layer
and opt-in recovery-ladder runs change output only when those inputs or flags are present.

**Tests.** Precedence tests (pad override vs net class vs `.kicad_dru` area/layer rule vs board
minimum); area-scoped tight clearance inside a BGA/QFP rule area with normal rules outside;
exact-shape solder-mask opening clearance (passing beside an L-shaped mask opening where a
bounding box blocks, refusing intrusion); user-layer keepout polygon and mounting-hole ring;
per-net layer restriction; `--keep-away` hard and soft modes; `sense:REF.PAD` Kelvin star-point
connectivity check; strict-mode refusal vs opt-in disclosed fab-floor escalation report;
`copper_connected()` and determinism.

**Cost / effort estimate.** Large (3 PRs: KiCad precedence + area/layer rule resolver, exact-shape
keepouts + `--keep-away`/layer costs/Kelvin sense, local finer-grid retry + opt-in disclosed fab
floors). Key risk: `.kicad_dru` expression generality (supporting KiCad's full condition language
deterministically without per-move evaluation blow-up in the A* hot loop; must pre-compile rules
into spatial/class lookup tables).

**Done when.** Area-scoped and per-layer `.kicad_dru` fixtures, exact-shape solder-mask openings,
user-layer keepouts, per-net layer restrictions, `--keep-away` and Kelvin sense fixtures all pass
KiCad 10.0.8 DRC with zero new violations; opt-in local finer-grid recovery + disclosed fab floor
recovers K1's `no-terminal` and `fine-pitch` opens on `rp2350_fpga_eensy_prePlane`, `tigard`,
`watchy`, `orangecrab_ext_pll` and `haasoscope_pro_max_test` with full per-net disclosure; default
strict-mode runs on all 29 boards remain byte-identical with zero new DRC.

### 68. Native copper pours, plane connections, thermal reliefs and stitching vias

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#210` `c1a0c8af`, `#222` `bf3faddc`, `#225` `ab1284d6`, and `#240` `c72a115f`, Step `W6`):** Shipped opt-in `--auto-planes`, `--plane NET:LAYER`, split planes, `--plane-share R`, native KiCad 10 zone I/O (`#210`), real-board validation on `pico-ice` and `ESP32-C3-DevKit-Lipo` (`#222`), IPC-2152 copper-weight sizing, multi-via taps, stitching/return vias, `--obstacle-zones`, and post-refill thermal auditor (`#225`), plus production hardening P0-1..P2-7 (`#240`). Concave split-plane / thermal-island hardening follow-ups sit in item 93.

**Prioritized into Wave 1 (Lee, 2026-12-15 — Step `W6` ready now, `W1` settled):** Pulled forward from KRT parity into **Wave 1** alongside items `17` and `65` (zone slice) under Lee's settled `W1` contract in [POWER_CURRENT.md](POWER_CURRENT.md#settled-contract-lee-2026-12-15--closes-step-w1): opt-in `--auto-planes` + `--plane NET:LAYER`, whole-board + multi-net split inner planes + local pours, geometric/rail selection paired with IPC-2152 (`10 °C` rise, native stackup `thickness_um`), native KiCad `(zone ...)` emission with thermal reliefs / solid-connect, and automated KiCad `10.0.8` zone refill + DRC (`0` isolated/starved pads, `0` new DRC). Clean-room additions audited from `melihkarakelle/metalrouter` and `parisxmas/fastroute` (2026-12-15) are folded into **Do** below.

**Why.** Item 17 introduces current-driven width/pour selection and isolated-pad repair, but a
Specctra session cannot create or modify KiCad copper zones ([KRT_PARITY.md](KRT_PARITY.md),
"Power and planes"). In Step K1's ledger (PR #154), only two KRT boards ship copper pour zones
(`flat_hierarchy` and `sonde_u`, both `GND`, 100% routed); the 12 incomplete KRT boards ship
pre-plane, yet **249 of the 1,045 opens (23.8%)** sit on power/ground rails across six multi-layer
boards designed for planes (`haasoscope_pro_max_test` 80, `orangecrab_ext_pll` 76, `glasgow_revC`
39, `ulx3s` 29, `rp2350_fpga_eensy_prePlane` 21, `watchy` 4), and on the 8 demos the designers
used planes for 218 connections on `video`, 112 on `coldfire`, 33 on `StickHub` and 3 on
`interf_u`.

**Do.**
- Build on item 17 (current-driven copper decisions) and item 65 (native `.kicad_pcb` zone I/O)
  to create and write native KiCad `(zone ...)` copper pours on assigned layers: whole-board
  planes, local power pours, and multi-net split planes on one layer partitioned cleanly around
  routed spines.
- Weld pads to their pour layer (with thermal-relief spoke clearances reserved during signal
  routing) and tap off-layer pads via short stubs and power vias into the plane.
- Detect and repair pour islands cut off by signal tracks or via clearances after routing, and tap
  any pad that KiCad's refill cannot reach (`--verify-refill`).
- Add deterministic stitching and return-path generators: plane-pair stitching-via lattices (pitch
  explicit or derived from a maximum frequency), board-edge via fences, thermal-via arrays under
  exposed QFN/power pads, and ground return vias placed beside signal and differential-pair layer
  transitions where ground planes span both layers.
- Complete KRT's wide power-track support: tapered neck-down through pinches that widens back to
  the full required power width once past the bottleneck.
- Fold in clean-room plane-fanout and zone-keepout enhancements (2026-12-15):
  - **Hierarchical shared plane-via clustering (`--plane-share R`, from `metalrouter`):** 3-level
    leader/follower clustering of nearby low-current off-layer pads to share a plane via within
    radius `R`, strictly respecting per-pad IPC-2152 ampacity so high-current pads keep dedicated
    vias/arrays.
  - **Direct plane targeting, rippable plane vias, fixed zone-stitching equivalence, and
    `--obstacle-zones=NET_OR_CLASS` (from `fastroute`):** allow A* to target a valid plane landing
    directly rather than routing to a fixed stub endpoint, permit congested plane vias to rip up
    and relocate during negotiation, treat existing zone-stitching vias as equivalent plane
    connection terminals, and honor fill-polygon keepout zones (`--obstacle-zones=NET_OR_CLASS`).

**Representative boards.** `flat_hierarchy` and `sonde_u` (existing `GND` pours),
`rp2350_fpga_eensy_prePlane` (pre-plane 6L, 21 rail opens), `haasoscope_pro_max_test` (10L, 80
rail opens), `orangecrab_ext_pll` (6L, 76 rail opens), `glasgow_revC` (4L, 39 rail opens),
`ulx3s` (4L, 29 rail opens), `qfn_interior_pads` (exposed pad thermal array), plus `coldfire`,
`video` and `StickHub` (designer pours).

**Output.** Unchanged when native pour/stitching options are off (default 29-board stripped-pour
baselines remain byte-identical). Writes native zones, stitching vias and return vias when
enabled.

**Tests.** Synthetic split-plane board with two power rails on one inner layer; starved-thermal
avoidance and cut-off island repair verified after KiCad 10.0.8 zone refill; stitching lattice
pitch, edge-fence clearance and exposed-pad thermal array checks; ground return-via placement
beside signal/pair vias with clearance verification; wide-narrow-wide tapered power track;
`copper_connected()`, KiCad DRC and 1-vs-N thread determinism.

**Cost / effort estimate.** Large (2–3 PRs: native zone/split-plane generation + thermal-spoke
reservation, island repair + refill verification + tapered wide tracks, stitching/fence/thermal/
return-via generators). Key risk: discrepancies between HyperRoute's internal pour-flood
approximation and KiCad's exact Clipper zone-refill engine (must verify against KiCad refill and
reserve conservative spoke margins).

**Done when.** Synthetic pour, split-plane, stitching-lattice, edge-fence, thermal-array and
return-via fixtures pass KiCad 10.0.8 zone refill and DRC with zero new violations and zero
isolated/starved pads; on `rp2350_fpga_eensy_prePlane`, `glasgow_revC` and `coldfire` with native
planes enabled, power/ground rail opens drop to zero after KiCad refill with zero new DRC; default
routing on all 29 boards stays byte-identical.

### 69. Single-ended length matching and bus/group delay matching

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#215` `d95ddd92`):** Implemented single-ended length and bus/group delay matching (including DDR/byte-lane grouping, microstrip/stripline ps/layer delay, via-barrel + `die_length`, cross-series-component chains, multi-run 45° meanders, and matched-net protection) in `src/length_match.cpp`. Shared native `(arc ...)` copper parsing follow-up sits in item 90.

**Why.** Items 58–60 cover differential-pair delay/skew inspection, offline meander validation and
intra-pair skew tuning, leaving single-ended length matching and multi-net bus/group delay
matching uncovered ([KRT_PARITY.md](KRT_PARITY.md), "Length and delay" and "Differential pairs").
DDR/memory interfaces in the KRT corpus — notably the four `fb_t2q_*` Allwinner H3–DDR3 bus
boards (`DDR3_Signal` byte lanes and clock/strobe pairs), `orangecrab_ext_pll` (`RAM_D*`,
`RAM_CK+/-`) and `haasoscope_pro_max_test` (10L FPGA/DDR) — require matching across byte lanes,
address/command groups and differential pairs together, including via-barrel and pad-to-die delay.

**Do.**
- Extend item 58's electrical-length/delay model and item 60's validated meander engine using item
  65's native stackup, `(die_length ...)` and `.kicad_pro` tuning profiles:
  - Group definition by explicit net patterns, KiCad 10 tuning profiles, or `auto` classification
    for DDR2–DDR5 and LPDDR4/5 byte lanes and command/address groups.
  - End-to-end measurement summing routed copper, per-layer propagation delay (`--time-matching`,
    ps/layer distinguishing microstrip vs stripline from the stackup), stackup via-barrel delay,
    and per-pad `(die_length ...)`.
  - Cross-series-component chain matching (e.g. matching end-to-end across series termination
    resistors or AC-coupling capacitors), plus matching a differential pair against a group target.
- Generate clearance-verified 45° trombone meanders that spill across multiple straight runs when
  one segment lacks room, respecting every DRC, rule-area, keepout and differential-coupling
  constraint, and mark matched nets protected (item 65) so later passes do not rip them up.
- Emit a structured JSON/CLI matching report per group showing target, achieved length/delay,
  shortfall (if area-bounded, never silently breaking DRC), meander count and model assumptions.

**Representative boards.** `fb_t2q_fresh`, `fb_t2q_human`, `fb_t2q_pairs`, `fb_t2q_pairs2`
(Allwinner H3–DDR3 16-bit bus), `orangecrab_ext_pll` (`RAM_D*` / `RAM_CK+/-`),
`haasoscope_pro_max_test` (10L FPGA/DDR stackup), `lvds_converter_dualclk` (multi-pair matching),
plus synthetic single-ended, microstrip-vs-stripline, pad-to-die and series-capacitor fixtures.

**Output.** Unchanged unless length/delay matching is requested. Writes tuned meanders and
protection flags when enabled.

**Tests.** Single-ended byte-lane group matched within tolerance; microstrip vs stripline delay
equality (unequal physical lengths yielding equal ps delay); non-zero `(die_length ...)` and
stackup via-barrel inclusion; cross-series-capacitor end-to-end matching; multi-run spillover
meander around an obstacle; impossible-room shortfall reported cleanly without DRC errors;
protected matched net preserved across subsequent incremental/cleanup passes; `copper_connected()`,
KiCad 10.0.8 DRC and determinism.

**Cost / effort estimate.** Medium–Large (2 PRs: group/chain delay model + `auto` DDR/tuning-profile
parser + JSON report, clearance-verified multi-run single-ended/pair-to-group meander generator +
protection). Key risk: meandering inside tight DDR corridors causing clearance/crosstalk
collisions or failing to find legal spillover segments without moving adjacent nets.

**Done when.** Synthetic single-ended, DDR byte-lane, microstrip/stripline delay, pad-to-die and
series-capacitor fixtures meet their stated length/delay tolerances (or report exact shortfall
when physically bounded) with zero new KiCad 10.0.8 DRC violations, protected nets surviving
cleanup, and deterministic output across thread counts; `fb_t2q_human` / `fb_t2q_fresh` and
`lvds_converter_dualclk` report and tune cleanly; default routing on all 29 boards stays
byte-identical.

### 70. Dense BGA/QFN escape parity, bus corridors and guide polylines

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#224` `cbfd5814`, `#248` `2ac4c37c`, and `#251` `cc77bd42`):** Shipped deterministic bus corridors, `User.*` guide polylines, allow-listed Hungarian pin swapping with ECO report (`#224`), BGA/QFN escape parity and pin-swap orchestration (`#248`), and unified CLI wiring (`#251`). Standalone `--pin-swap` CLI flag sits in item 91.

**Why.** Item 55 tests directional escape lanes and ordered bus fan-outs on regular arrays, while
KRT also provides full BGA/QFN fanout utilities, endpoint-clustered bus corridors, user-layer
guide polylines and interchangeable pin/target swaps ([KRT_PARITY.md](KRT_PARITY.md), "Package
escape" and "Buses and guidance"). In Step K1's cause ledger (PR #154), **633 of 1,045 KRT opens
(60.6%) are BGA `boxed-in` balls** (`haasoscope_pro_max_test` `U1`/`U3` 234, `ulx3s` `U1` 213,
`orangecrab_ext_pll` `U3`/`U4` 128, `glasgow_revC` `U30` 58), and **54 of 68 `congestion` opens
(79.4%) sit on the four `fb_t2q_*` Allwinner H3–DDR3 BGA-to-BGA bus benches**. (KRT's CP-SAT
whole-bus step `awx/route_bus.py` stays outside HyperRoute's deterministic core because of its
multi-minute runtime on 51 nets and cross-machine non-determinism; decoupling-capacitor moves
stay in placement items 42 and 46 per decision K2.)

**Do.**
- Extend item 55 and `src/router_escape.cpp` to full KRT package-escape parity using item 66's
  partial-span/in-pad vias and item 65's native I/O:
  - **BGA fanout:** concentric ring-by-ring dog-bones, between-ball escape channels, staggered and
    rotated arrays on either board face, via-in-pad for fine-pitch interior balls, coupled
    differential-pair ball escapes, and direct plane-ball drops to power/ground layers.
  - **QFN/QFP fanout:** straight stubs, 45° fans, room sharing between neighbouring packages, and
    under-pad escapes (targeting `qfn_interior_pads`, `qfn_csi_underpad_diff` and
    `qfn_underpad_coupling`).
- Add deterministic `--bus` guidance: cluster nets with co-located endpoints, plan one shared
  corridor on the coarse/global router, and route members middle-out with a neighbour-attraction
  cost (plus optional stub layer-swapping before detailed routing to save vias).
- Read user-layer guide polylines (item 65) and follow them as ordered soft/hard waypoints during
  global and detailed search.
- Add opt-in Hungarian-method interchangeable pin and target swapping (only for explicitly
  declared swappable pin groups / allow-listed differential polarities), writing updated pad nets
  via item 65's native `.kicad_pcb` writer alongside a machine-readable ECO swap report (also
  covering TopoR gap 10 for PCB-side swaps).

**Representative boards.** `haasoscope_pro_max_test` (234 BGA opens), `ulx3s` (213 BGA opens),
`orangecrab_ext_pll` (128 BGA opens), `glasgow_revC` (58 BGA opens), `fb_t2q_fresh` /
`fb_t2q_human` / `fb_t2q_pairs` / `fb_t2q_pairs2` (54 DDR3 bus congestion opens),
`qfn_csi_underpad_diff`, `qfn_diffpair_escape`, `qfn_interior_pads`, `qfn_underpad_coupling`, and
`cap_chain`.

**Output.** Opt-in until measured across all 29 boards on Lee's PC; default routing unchanged when
disabled.

**Tests.** Regular, staggered and 45°-rotated BGA escape fixtures (checking escaped balls, ring
ordering, plane drops and pair escapes); QFN 45° fan, neighbouring-chip room sharing and under-pad
escape fixtures; `--bus` corridor fixture comparing crossing count and wirelength against plain
routing; user-layer guide polyline waypoint fixture; allow-listed pin/target swap fixture verifying
native pad-net write-back, ECO report and refusal on non-swappable pins; `copper_connected()`,
KiCad 10.0.8 DRC and 1-vs-N thread determinism.

**Cost / effort estimate.** Large (3 PRs: full BGA/QFN escape parity on top of 55/66, deterministic
`--bus` clustering/middle-out corridors + user-layer guide polylines, allow-listed Hungarian pin/
target swaps + ECO output). Key risk: pre-placed escapes inflating via count or boxing in non-BGA
nets (as observed on earlier `--escape-planner` runs in item 29); every escape pass must verify
net connectivity gain without regressing the 8 demos or via budgets.

**Done when.** On `haasoscope_pro_max_test`, `ulx3s`, `orangecrab_ext_pll` and `glasgow_revC`
(with their native rules/via spans enabled), BGA `boxed-in` opens drop materially with zero new
KiCad 10.0.8 DRC violations; `qfn_*` fixtures escape cleanly under-pad and in pairs; `--bus`
recovers congestion opens on `fb_t2q_*` with deterministic output across thread counts; guide
polylines and allow-listed pin swaps pass native round-trip and ECO verification; PC timings and
29-board comparisons are recorded.

### 71. Post-route electrical, manufacturing and hygiene audits, impedance solver and teardrops

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#216` `360f8714`, `#227` `883eb01e`, `#247` `0c16be22`, and `#219` `10426192`):** Shipped stackup impedance solver, whole-board SI/hygiene audit, improvement gate, and verdict engine (`#216`), native KiCad 8/9/10 teardrops, fab max-drill & decoupling PI audits (`#227`), unified post-route audit pipeline, HTML/JSON reports, gated teardrops & CLI (`#247`), plus zero-SWIG selective-color SVG/HTML visual PCB audit & diff report tool (`#219`). Per-netclass decoupling override follow-up sits in item 91.

**Why.** HyperRoute verifies copper clearances and item 16 defines six final-copper clean-up audit
counts (right-angle corners, acute corners, stubs, vias in SMD pads, width changes, close-run
length), while item 58 inspects one declared differential pair. KRT also provides a stackup
impedance solver, whole-board signal-integrity audits (target impedance, continuous reference
planes, return-via coverage), a broader manufacturing/hygiene pass and report (redundant loops,
acid traps, soft joints, dangling vias, long off-grid segments, pad entry, mounting holes,
mask/silk checks), opt-in teardrops (`--add-teardrops`), a single designer verdict
(`check_complete`), and a step-level improvement gate that reverts any post-route step that
worsens the board ([KRT_PARITY.md](KRT_PARITY.md), "Rules and manufacturability" and "Checking,
clean-up and reports").

**Do.**
- **Stackup impedance solver:** from item 65's `.kicad_pcb` stackup, compute single-ended and
  differential track widths/gaps per layer for microstrip, stripline and coplanar waveguide
  geometries (explicitly citing the analytical equations and valid bounds, refusing when stackup
  data is missing or out of model range), with opt-in pre-route width/gap application and
  per-layer reporting.
- **Whole-board electrical / SI audits** (widening item 58 from one pair to all declared/classed
  high-speed nets): per-segment impedance deviation against target, reference-plane continuity
  across item 68's pours/planes (flagging splits/voids beneath signals), and return-via proximity
  at every signal layer transition.
- **Hygiene & manufacturing pass + report** (building on item 16's audit columns): detect and,
  where safe and deterministic, repair orphan stubs, redundant loops, acute-angle acid traps,
  soft/sliver joints, dangling vias, long off-grid segments, bad pad entries, mounting-hole
  clearances, and solder-mask/silkscreen hazards (including `StickHub` logo mask bridges and
  `ulx3s` silkscreen preservation).
- **Opt-in teardrops (`--add-teardrops`):** generate deterministic KiCad-compatible teardrops at
  pad and via junctions via item 65's native writer, verified against KiCad 10.0.8 DRC.
- **Single verdict and step-level improvement gate:** emit one deterministic JSON + CLI verdict
  (`complete-clean`, `complete-escalated` when item 67's fab floor was used, `incomplete`, or
  `drc-failed`) and gate each post-route pass so any pass that loses a connection, adds a
  violation or worsens the declared objective is rolled back automatically.

**Representative boards.** `haasoscope_pro_max_test` (10L stackup), `ulx3s` (4L stackup + mask/
silkscreen logotypes), `glasgow_revC` (4L stackup), `lvds_converter_dualclk` (stackup + pairs),
`fb_t2q_human` (human-routed DDR3 baseline), `flat_hierarchy` (native teardrops + `GND` pour),
`StickHub` (solder-mask openings), plus synthetic hygiene, acid-trap, reference-split and
impedance fixtures.

**Output.** Audits and verdicts are read-only by default (zero route change). Hygiene repairs and
`--add-teardrops` are opt-in and gated by connectivity and DRC.

**Tests.** Analytical impedance cross-check against published reference tables (microstrip,
stripline, coplanar, differential) plus missing-stackup refusal; synthetic fixtures for every
hygiene hazard (orphan stub, redundant loop, acute acid trap, dangling via, mask/silk hazard,
split reference plane, missing return via) checking exact coordinates and counts; teardrop
generation verified with zero new KiCad DRC; improvement gate rollback on an intentionally
regressing pass; single verdict JSON schema and exit codes; determinism across platforms.

**Cost / effort estimate.** Medium–Large (2–3 PRs: stackup impedance solver + whole-board SI audit,
hygiene pass/report + teardrops, single verdict + step-level improvement gate). Key risk:
analytical impedance formulas diverging from field solvers on extreme trace/dielectric ratios
(must publish stated accuracy bounds and refuse out-of-range inputs rather than guessing).

**Done when.** Impedance solver matches published reference cases within stated bounds and refuses
incomplete stackups with a specific reason; synthetic fixtures trigger and verify every electrical,
hygiene and mask/silk audit class; `--add-teardrops` passes KiCad 10.0.8 DRC with zero new
violations on `flat_hierarchy` and synthetic fixtures; the improvement gate rolls back a regressing
step cleanly; the single verdict classifies all 29 boards consistently with KiCad DRC; default
routing remains byte-identical.

### 72. Whole-board routing orchestrator, declarative routing plans and IPC plugin parity tabs

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#220` `e0118061`, `#221` `b8b6a21b`, and `#251` `cc77bd42`):** Shipped declarative versioned JSON routing plan schema and deterministic multi-stage orchestrator (`#220`), KiCad IPC plugin 8-tab parity model, settings persistence, and JSON plan builder (`#221`), and unified CLI/IPC parity wiring (`#251`). Interactive wx live-editor wiring and native zone commit sit in item 92. Item 174 supplies the missing native plan handlers and 182 checks board verdicts.

**Why.** Once items 55–60 and 65–71 exist, a designer still needs one command and one plugin UI to
run them together in order — matching KRT's `autoroute.py` whole-board pipeline, replayable JSON
routing plans and multi-tab KiCad dialog ([KRT_PARITY.md](KRT_PARITY.md), "Interfaces"). Placement
(items 42–49, 61; decision K2), Claude Code agent skills and 2D/3D renders/movies (decision K3)
remain explicitly outside this item.

**Do.**
- **Whole-board orchestrator (`--autoroute` / subcommand):** run a deterministic multi-stage
  pipeline — native board load & rule resolution (65, 67), planes/pours (17, 68), BGA/QFN escapes
  (55, 66, 70), differential pairs (56–60), signal & bus routing (70), length/delay matching (69),
  clean-up/hygiene/teardrops (16, 71) — grading each stage through item 71's improvement gate and
  emitting one consolidated report and single verdict.
- **Declarative JSON routing plans:** define a versioned schema for multi-step routing chains
  (`--plan FILE`, `--save-plan FILE`), rejecting unknown keys at load time, so any pipeline can be
  saved, committed beside a board, replayed headlessly in CI/CLI or loaded in the IPC plugin with
  byte-identical results.
- **KiCad IPC plugin parity tabs:** extend item 7 and item 63's IPC plugin dialog with tabs for
  Auto, Route, Rules/Advanced, Differential, Fanout, Planes, Matching/Audit and Log/Plan, sharing
  the preview/Apply/Discard single-undo safety contract (item 63) and persisting per-project
  settings cleanly outside the board file.
- Update [USER_GUIDE.md](USER_GUIDE.md), `README.md` (plain text only for repo-only references),
  [ARCHITECTURE.md](ARCHITECTURE.md) and [KRT_PARITY.md](KRT_PARITY.md).

**Representative boards.** Multi-stage end-to-end validation across all 29 benchmark boards
(8 demos + 21 KRT boards), with documented showcase pipelines on `glasgow_revC`,
`orangecrab_ext_pll`, `ulx3s`, `haasoscope_pro_max_test`, `lvds_converter_dualclk`,
`fb_t2q_fresh` and `coldfire`.

**Output.** Single-stage default CLI routing remains byte-identical. Orchestrator and plugin tabs
produce deterministic multi-stage boards and saved plans when invoked.

**Tests.** Headless JSON plan schema validation (including unknown-key rejection and stage rollback
on failure); byte-identical replay of a saved plan from CLI and from the mocked IPC plugin across
1 and N threads; persisted plugin settings round-trip; `tests/python/test_plugin.py` live-flow
coverage ≥ 80% (90% preferred); `tools/check_options.py` and `tools/check_release_zip.py` (IPC
plugin archive contents).

**Cost / effort estimate.** Medium (2 PRs: headless orchestrator + versioned JSON plan schema and
CLI tests, IPC plugin parity tabs + settings persistence + docs). Key risk: UI complexity and
headless test coverage of new IPC plugin tabs (keep all plan building, validation and execution
logic in headless Python modules tested without a GUI, leaving thin UI bindings).

**Done when.** A saved JSON plan runs end to end from the CLI and from the KiCad IPC plugin with
byte-identical output across 1 and N threads, stage-level rollback verified on a failing stage,
single-undo Apply/Discard preserved in KiCad 10, zero new DRC across the showcase boards and all
29 benchmark boards, `tools/check_options.py` and `tools/check_release_zip.py` green, and PC
end-to-end times recorded.

### Phase O: added on 2026-12-14: multicore compute utilization (items 73 to 78, steps MC1–MC6)

Six staged items (73 to 78), approved by Lee on 2026-12-14 and tracked in the `MC · Multicore
compute` lane of [NEXT_STEPS.md](NEXT_STEPS.md), designed to saturate the 16-core / 32-thread AMD
Ryzen 9 9950X3D2 (192 MiB dual-X3D L3, 128 GB RAM) across both `--wide-batch` and default
sequential routing. Every item holds to the standing bars of [AGENTS.md](../AGENTS.md):
- **Zero new KiCad 10.0.8 DRC violations on every benchmark board (29/29).**
- **Deterministic output across machines, operating systems and thread counts (`1t == Nt`).**
  Budgets are counted in A* expansions or fixed iteration counts, never wall seconds; ties break on
  fixed node/net indices; `-ffp-contract=off` stays.
- **Exclusive-PC timing under the Step M2 protocol** (ordinary pages by default; `--pin-main-cpu`
  from Step M3 where pinned arms are compared), reporting `min`, `median`, `max`, spread and exact
  `.ses` SHA-256 + expansion parity on all 29 boards (with screen subsets labelled as screens).
- **Router tests check `copper_connected()` as well as the verifier**, every new CLI option passes
  `tools/check_options.py`, every new source file is named in [ARCHITECTURE.md](ARCHITECTURE.md),
  and line coverage stays `>= 90%` (`src`/`include`) and `>= 80%` (`tools`/`kicad_plugin`).

### 73. Unblock `--wide-batch` worker cap and thread/memory scaling

**Status:** done 2026-12-14

**Closeout (#187 `7d131e35`, 2026-12-14, [evidence](../bench/sweeps/2026-12-14_s9-s10-mc1-wide-batch-scaling/README.md)).**
Exclusive-PC pinned (`--pin-main-cpu 20`, ordinary pages, 35 runs, `1t == 4t == 8t == 16t == 32t`
bit-identical) scaling passed the `>= 25%` kill bar on `video` (`8w` beat `4w` negotiation by
**`-31.6%`**, `5.01×` vs `1t`, `3.31×` total vs pinned default `32t`; `16w` beat `4w` by
**`-41.5%`**, `5.86×` vs `1t`, `3.50×` total; `32w` regressed at `18.0 GiB` Peak Private Commit;
`coldfire` missed at `-12.6%`) and exposed Step C6's `39%–41%` serial `layer-change reroute`, directly
gating and launching MC2 (#190) and MC3 (#193).

**Why.** Step S5 (#184) revealed that default `--max-scratch-mb 2048` silently caps `--wide-batch`
to only `4` workers on `video` (`~486–637 MiB/worker` flat whole-board scratch) and `9` workers on
`coldfire`, holding `video` at `2.73×` (`< 3.00×` Step S8 bar) and leaving 12–28 logical CPUs idle.
Before redesigning scratch memory or parallelizing late phases, we need exact pinned PC scaling
curves (`1t/4t/8t/16t/32t`), effective CPU utilization, and peak RAM across uncapped worker counts.

**Do.**
- Measure `1t`, `4t`, `8t`, `16t`, and `32t` under `--wide-batch` on `video` and
  `kit-dev-coldfire-xilinx_5213` on Lee's PC in an exclusive M2 slot with Step M3 CCD1 main-thread
  pinning (`--pin-main-cpu 20`, workers unrestricted on `0xffffffff`, ordinary pages), lifting
  `--max-scratch-mb` (`24576` MiB) beside the default `2048` MiB baseline and pinned default `32t`.
- Record per-phase timings, effective CPU % (`process_cpu_s / router_s`), Peak Private Commit RAM,
  and exact `1t == 4t == 8t == 16t == 32t` normalized `.ses` SHA-256 and expansion equality.
- Feed the resulting scaling verdicts into Steps S9 (item 12), S10 (item 13), S8 (item 64), and the
  prioritization of items 74 (`MC2`) and 75 (`MC3`).

**Tests.** Exact `.ses` SHA-256 and expansion equality across all thread counts (`1t/4t/8t/16t/32t`),
live main/worker affinity audit (`main == cpu20`, workers `0xffffffff`), `large_pages.status == "off"`,
and `test_briefs.py` / `test_tools.py` / `check_options.py` green.

**Kill criterion.** Negotiation speedup at `8–16` workers vs `4` workers must reach **`>= 25%`**
(`>= 1.33×`); if uncapped workers fail to beat `4w` by `25%`, do not invest in worker-scratch
compression (item 75) solely for higher worker counts.

**Done when.** The exclusive-PC scaling sweep and raw `results.json` are filed and merged (PR #187
open on `dafcb29c`: `video` negotiation `8w` `-31.6%` / `5.01×` vs `1t` and `16w` `-41.5%` /
`5.86×` — **PASS**, `video` total `3.31×` / `3.50×` vs pinned default `32t`; `coldfire` `-12.6%`
**MISS**; `32w` regresses at `18.0 GiB` commit; Step S10 late phases short at `1.66×/2.43×` pre-C6
and `1.29×/1.69×` full due to `39%–41%` serial `layer-change reroute`), and `docs/PERFORMANCE.md`
records the verdicts.

### 74. Parallelize `layer-change reroute` via `RepairOverlay` and DROP-LNS / checkerboard

**Status:** done 2026-12-15

**Closeout (#190 `59d8b892` + M2 qualification #194 `842c6d68`, 2026-12-15, [evidence](../bench/sweeps/2026-12-14_mc2-s7-mc3-m2-qualification/README.md)).**
Parallelized `reroute_layer_changes()` (`100%` parallel LCR via sparse `RepairOverlay` and canonical
net-order commit in `src/router_cleanup.cpp`, unit-tested in `tests/test_parallel_via_reduce.cpp`).
Exclusive-PC M2 timing passed the `>= 2.5×` kill bar on **both** target boards at `8t` vs `1t`:
**`2.56×`** on `video` (`26.90 -> 10.53 s`; `16t`: `2.61×`) and **`2.56×`** on `coldfire`
(`7.71 -> 3.01 s`; `16t`: `2.69×`), with exact `1t == 4t == 8t == 16t` `.ses` SHA-256 determinism,
`0` new KiCad 10.0.8 DRC, and byte-identical default routing.

**Why.** PR #187 (`MC1` / Step S10) showed that Step C6's `reroute_layer_changes()` runs serially
on `ctx_[0]` and now accounts for **`39.4%` (`28.42 s`)** of `8t` router time on `video` and
**`41.1%` (`8.76 s`)** on `coldfire`, single-handedly holding Step S10 (item 13) below `3.0×` and
capping `--wide-batch` whole-board speedup.

**Do.**
- Parallelize `reroute_layer_changes()` under `--wide-batch` by partitioning candidate nets into
  spatially independent batches (DROP-LNS / checkerboard conflict-free windows) evaluated across
  workers on per-worker sparse `RepairOverlay` instances (reusing Step S6's overlay machinery).
- Commit accepted via-reducing replacements in canonical deterministic net order, rejecting any
  later candidate whose read/write footprint collides with an earlier accepted move in the batch
  (re-queueing conflicted candidates for the next wave), so `1t == 4t == 8t == 16t == 32t` produce
  byte-identical `.ses` files and exact expansion counts.
- Preserve all Step C6 invariants: `foreign_pour_mask` guard (`StickHub --keep-pours`), `0` lost
  connections, `0` new KiCad 10.0.8 DRC across all 29 boards, and byte-identical default routing
  when `--wide-batch` is off.

**Tests.** Multi-net synthetic fixtures exercising parallel `layer-change reroute` with colliding
and disjoint candidates verifying `copper_connected()`, `verify_routes()`, and exact `1t == 4t == 8t`
determinism; full 29-board KiCad 10.0.8 DRC (`0` new violations) and interleaved M2 PC A/B timing.

**Kill criterion.** **`>= 2.5×`** phase speedup on `layer-change reroute` on both `video` and
`kit-dev-coldfire-xilinx_5213` at `8t` vs `1t` (and `1t == Nt` deterministic, `0` new DRC). If the
parallel pass fails to reach `2.5×` on both boards or regresses vias/connections materially, drop the
candidate and record why.

**Done when.** Parallel `layer-change reroute` is merged under `--wide-batch` with `1t == Nt`
determinism across all 29 boards, `0` new KiCad 10.0.8 DRC, default routing byte-identical, and
exclusive-PC M2 timings confirming `>= 2.5×` phase speedup on `video` and `coldfire`.

### 75. Two-level `32×32` tile-paged per-worker A* scratch

**Status:** done 2026-12-15

**Closeout (#193 `fe54818a` + M2 qualification #196 `2b50986d`, 2026-12-15, [implementation](../bench/sweeps/2026-12-14_mc3-tile-paged-scratch/README.md), [M2 KEEP verdict](../bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md)).**
After PR #194 caught `+6.97%–7.41%` `1t` overhead and slab-free page-fault churn in the initial pure-paged
prototype, Hybrid MC3b added zero-overhead templated flat-vs-paged dispatch (`scratch_mode: "flat"`
when flat fits `want`, `"paged"` when paging unlocks more workers) and zero-fill `recycle_warm()`.
Exclusive-PC M2 re-qualification (#196) returned **KEEP**:
- **Kill Criterion A (`1t` overhead `<= 3%`):** **PASS** on all 4 boards (`coldfire +0.14%`, `ulx3s -1.14%`, `glasgow_revC +0.46%`, `video -5.12%`; `coldfire 8t -3.83%`).
- **Kill Criterion B (default `2 GiB` net wall gain `>= 15%`):** **PASS** — `video` (`4w -> 16w`) **`1.41×` (`-29.01%`, `93.01 -> 66.03 s`)**, matching `16w` flat `24 GiB` within `+2.23%` (`64.59 -> 66.03 s`) at **`2.62×` less RAM** (`11,752 -> 4,492 MiB` Peak PF, `-36.54%` page faults).
- **Kill Criterion C (`100%` bit-identity):** **PASS** across all boards, both modes, and all thread counts (`0` new DRC).

**Why.** Each A* worker currently allocates flat whole-board `NodeRec`, `SiteRec`, and `OccMemo`
arrays (`~486–637 MiB` per worker on `video`), so default `--max-scratch-mb 2048` caps `video` to
`4` workers, and lifting the cap in PR #187 (`MC1`) drives Peak Private Commit to `6.2 GiB` (`8w`),
`10.4 GiB` (`16w`), and `18.0 GiB` (`32w`), causing a `negotiate 1` page-fault storm (`+58%` CPU
inflation) and thrashing the 192 MiB dual-X3D L3 cache. Most individual A* searches touch only a
localized bounding region of the board.

**Do.**
- Replace flat whole-board per-worker `NodeRec`, `SiteRec`, and `OccMemo` arrays in
  `src/router_internal.hpp`, `src/router_grid.cpp`, and `src/router_search.cpp` with a 2-level
  directory of lazily allocated `32×32` spatial tile pages (`tile_idx = (y >> 5) * tile_nx + (x >> 5)`),
  reusing pooled tile slabs across searches with generation stamping so untouched regions allocate
  zero memory and stay out of L3/TLB.
- Update worker-count sizing (`--max-scratch-mb`) to account for tile-pooled working sets so `8–16`
  workers run comfortably inside the default `2 GiB` cap on `video` without page-fault storms.
- Preserve exact A* search semantics, tie-breaking, and bit-identical output across all 29 boards.

**Tests.** Unit tests for boundary/out-of-window tile allocation, generation-counter wraparound,
pool reuse, and memory cap enforcement; `29/29` bit-identical `.ses` SHA-256 and exact expansion
equality in both default and `--wide-batch` modes (`1t == 8t == 16t`); exclusive-PC M2 interleaved
A/B across all 29 boards (measuring `1t` overhead, `8t–16t` wall gain, and Peak Private Commit).

**Kill criterion.** **`1t` overhead `<= 3%`** (single-thread regression guard) **AND `>= 15%` net
wall-time gain at `8t–16t`** on `video` under default `--max-scratch-mb 2048` with `29/29`
bit-identical SHA-256. If `1t` slows by `> 3%` or `8t–16t` fails to gain `>= 15%`, reject and
record the measurements.

**Done when.** Tile-paged worker scratch is merged with `29/29` bit-identical `.ses` SHA-256,
`8–16` workers fitting inside default `2 GiB` on `video`, `1t` overhead `<= 3%`, and `>= 15%`
resolved `8t–16t` M2 wall-time gain recorded on Lee's PC.

### 76. Read-set Thread-Level Speculation (TLS) for default sequential routing

**Status:** done 2026-12-14

**Closeout (#189 `22f3de25`, 2026-12-14 — Stage 1 NO-GO, [evidence](../bench/sweeps/2026-12-14_mc4-tls-replay-screen/README.md)).**
Offline exact `3d_8x8` read/write overlap replay via `tools/tls_replay.py` (99% test coverage in
`tests/python/test_tls_replay.py`, `0` untraced expansions, `100%` `.ses` parity across 5 boards)
**failed** the `>= 60%` lookahead survival / `>= 1.80×` speedup kill gate on **`0/3` target boards**
(`video` `1.19×` / `15.8%` survival / `303%` waste at `W=8`; `coldfire` `1.25×` / `27.5%`; `ulx3s`
`1.58×` / `23.6%`) and `0/2` controls; lockstep wave TLS was `< 1.0×` on all 5 boards. No TLS code
was added to `GridRouter`; replay tooling is archived for future multi-thousand-net modular boards.

**Why.** Default sequential routing still runs at `~1.0×` thread scaling (`~1` core active out of
16) because net `i+1` may depend on copper stamped by net `i`. In practice, successive nets often
route in disjoint regions of the board, so speculative lookahead on sparse overlays can execute
`W-1` future nets in parallel and commit untouched results **bit-identically** to the sequential
run with zero route or baseline changes.

**Do.**
- **Stage 1 (offline replay screen — mandatory gate before writing router TLS code):** instrument
  exact `8×8` exact-copper bucket read sets and write sets during sequential negotiation/endgame
  and run an offline replay screen across `video`, `kit-dev-coldfire-xilinx_5213`, and `ulx3s` to
  measure lookahead survival rates for window widths `W = 2, 4, 8, 16`.
- **Stage 2 (only if Stage 1 passes its `>= 60%` kill gate):** implement deterministic read-set
  Thread-Level Speculation in `src/router_negotiate.cpp` / `src/router_search.cpp` using sparse
  `RepairOverlay` (from Step S6) and tile-paged scratch (item 75): route `W-1` lookahead nets
  speculatively against the committed snapshot while tracking each net's `8×8` bucket read set,
  commit net `i+k` verbatim if its read set does not intersect the write sets of committed nets
  `i..i+k-1`, and cleanly re-route aborted nets sequentially in canonical order.

**Tests.** Unit tests proving exact read/write bucket intersection detection (including cross-layer
via clearance and exact-copper rim checks), forced conflict/abort rollback, and bit-identical
`1t == 4t == 8t == 16t` sessions across all 29 boards with `0` route, expansion, or baseline drift.

**Kill criterion.** Stage 1 screen: **`>= 60%` lookahead survival** across `video`, `coldfire`, and
`ulx3s`; Stage 2 implementation: **`>= 1.8×` resolved M2 A/B speedup** on default sequential routing
with **`0` route/baseline changes** (`29/29` bit-identical SHA-256). Stop after Stage 1 if survival
falls below `60%`.

**Done when.** Either Stage 1 documents `< 60%` lookahead survival and closes the item cleanly as a
measured no-go, or Stage 2 merges with `29/29` bit-identical default `.ses` SHA-256, `0` new DRC,
and `>= 1.8×` resolved exclusive-PC speedup on default routing.

### 77. Single-CCD deterministic MultiQueue / epoch-KBFS inside one slow A* search

**Status:** done 2026-12-15

**Closeout (#200 `76149457` + M2 qualification #201 `c79bdf73`, 2026-12-15, [implementation](../bench/sweeps/2026-12-15_mc5-single-ccd-parallel-astar/README.md), [M2 qualification](../bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/README.md)).**
Implemented Design C (single-CCD `Q=8` sharded-ownership deterministic epoch-KBFS in `src/parallel_astar.hpp` and `src/router_search.cpp`, unit-tested in `tests/test_parallel_astar.cpp`) gated behind opt-in `--parallel-astar` (default OFF, preserving `100%` SHA-256 bit-identity on default and plain `--wide-batch` and restoring `video --wide-batch` `1,420/1,458`), with bounded spin-then-yield backoff (`par_spin_wait`), `hardware_concurrency()` worker cap, and safe Windows CCD pinning:
- **Solo `>= 100K` A* kill criterion (`>= 2.0×` inside 1 CCD):** **PASS** — `2.57×` median (`2.04×–3.96×`, 11/11 `>= 2.0×`) pure A* on `coldfire` solo `>= 100K` searches and `3.15×–3.23×` pure A* (`2.05×–2.08×` total including serial backward-heuristic rekey) on `video` `> 1M` `endgame` searches.
- **Exclusive M2 `--wide-batch` qualification (`#201`):** `1.26×` faster `endgame` on `video` (`-2.539 s`), `1.46×` on `ulx3s`, and `1.44×` on `glasgow_revC`, with `1t == 4t == 8t == 32t` bit-identical determinism and `0` new KiCad 10.0.8 DRC across all tested boards; kept opt-in (`--parallel-astar`) because `bend_cost = 0.25` arrival-direction tie-break divergence added `+2.40 s` in `second chance` and `-3` connections on `video` (`1,420 -> 1,417/1,458`). Serial backward-heuristic rekey (`29.9%–34.6%` of solo wall time) moves to item **79** (`MC7`).

**Why.** Even when multi-net phases scale across cores, solo single-net A* searches (`endgame`,
large stripped-pour power nets like `GND`/`+5V`, and late stragglers) remain strictly single-core
and form an Amdahl wall. Keeping intra-search parallelism inside a single 8-core / 96 MiB 3D
V-Cache CCD (using Step M3's CCD topology awareness) avoids cross-CCD Infinity Fabric coherence
traffic while accelerating individual `> 100K`-expansion searches.

**Do.**
- Prototype and benchmark intra-search parallelism confined to one 8-core / 96 MiB CCD for solo
  searches exceeding an expansion threshold (`> 100K` expansions): evaluate epoch-synchronized
  deterministic `K`-Best-First Search (popping top `K = 16–32` frontier nodes or the lowest
  `RadixHeap` bucket in parallel, expanding neighbors into worker-local buffers, and merging into
  shared state in deterministic canonical order) and FPT 2024 MultiQueue with an admissible stopping
  bound when `astar_weight <= 1`.
- Guarantee exact optimality (where `astar_weight <= 1`) and strict thread-count / cross-OS
  determinism (`1t == 4t == 8t`).

**Tests.** Synthetic large-maze and congested single-net fixtures verifying exact path cost
optimality, `copper_connected()`, `verify_routes()`, and `1t == 4t == 8t` byte-identical output;
exclusive-PC M2 interleaved A/B on solo `> 100K`-expansion searches from `video`, `coldfire`, and
`haasoscope_pro_max_test` (pinned within one 96 MiB CCD).

**Kill criterion.** **`>= 2.0×` resolved speedup inside 1 CCD** on solo A* searches with
`> 100K` expansions while preserving exact optimality and `1t == Nt` determinism. Reject and record
the figures if synchronization overhead caps speedup below `2.0×`.

**Done when.** Either single-CCD intra-search parallel A* merges meeting `>= 2.0×` on solo
`> 100K`-expansion searches with exact optimality, determinism, and `0` new DRC on 29/29 boards,
or the prototype is recorded as a measured no-go with its PC figures.

### 78. Zen 5 AVX-512 SoA exact-clearance and optional deterministic `--portfolio N`

**Status:** done 2026-12-15

**Closeout (#195 `924e203b` + #199 `d22b3b3d` + M2 qualification #201 `c79bdf73`, 2026-12-15, [MC6(b) evidence](../bench/sweeps/2026-12-14_mc6b-deterministic-portfolio/README.md), [MC6(a) M2 qualification](../bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/README.md)).**
- **Part (b) (`#195` `924e203b`, PASS `4.0×` over kill bar):** Opt-in deterministic `--portfolio N` (`src/router_portfolio.cpp`, `tests/test_portfolio.cpp`, default `--portfolio 1` bit-identical) closed **`+40` additional KiCad 10.0.8-verified clean connections** across 11 incomplete boards (`--portfolio 8`, `0` new DRC on all 11/11, `1t == 8t == 16t` exact `.ses` SHA-256 determinism): `+17` demos (`StickHub 226/226` 100%, `coldfire 534/534` 100% `-9` vias, `interf_u 199/200` `-6` vias, `video 1,439/1,458` `-37` vias) and `+23` KRT (`ulx3s +7`, `haasoscope_pro_max_test +6`, `fb_t2q_pairs2 +5`, `glasgow_revC +4`, `rp2350_fpga_eensy_prePlane +1`, `watchy -5` vias).
- **Part (a) (`#199` `d22b3b3d`, merged under Lee's relaxed memory/architecture keep criterion):** Zen 5 AVX-512 / AVX2 SoA exact-copper clearance (`src/exact_copper_simd.hpp`, `src/exact_copper_simd.cpp`, `src/exact_copper_simd_avx2.cpp`, `src/exact_copper_simd_avx512.cpp`, unit-tested in `tests/test_exact_clearance_simd.cpp`) with runtime CPUID + OS `XGETBV` dispatch delivered `29/29` default + `2/2` `--wide-batch` exact `.ses` SHA-256 bit-identity, `0` resolved slowdowns, and `2.75×–6.35×` kernel micro-screen speedup (exclusive M2 29-board qualification in `#201` measured `-1.56%` on 8 demos and `-3.44%` resolved on `coldfire --wide-batch` because 96.1% of buckets currently hold `<= 8` entries, while keeping the SoA/SIMD foundation in place for denser boards).

**Why.** Two orthogonal high-leverage compute opportunities remain on Lee's Ryzen 9 9950X3D2
(Zen 5 full-width 512-bit SIMD and 16 physical cores across two 96 MiB CCDs):
1. **Part (a) — Zen 5 AVX-512 SoA exact-clearance:** Step S1 (#181) proved exact-copper clearance
   was the single largest scalar hot spot (`1.525×` via `8×8` spatial buckets), and remaining bucket
   scans still execute scalar per-primitive checks. Packing `ExactTrack` and `ExactVia` buckets in
   `int32` Structure-of-Arrays (SoA) layout enables branchless 16-wide `__mmask16` exact integer
   clearance on Zen 5 with zero route changes.
2. **Part (b) — Optional deterministic `--portfolio N`:** On difficult boards where extra cores are
   available across both CCDs, racing `N` (`4–8`) deterministic net-order / negotiation-schedule
   attempts in parallel and selecting the single best legal board by a fixed lexicographic ranking
   `(0 DRC / verifier clean, most routed, fewest vias, shortest length, lowest attempt index)` turns
   idle cores directly into extra clean routed connections (revisiting the literature lead kept in
   section 5).

**Do.**
- **Part (a):** Repack `ExactTrack` / `ExactVia` spatial buckets in `src/obstacles.hpp` /
  `src/geometry.cpp` / `src/router_search.cpp` into 64-byte-aligned `int32` SoA arrays with runtime
  or target-gated AVX-512 (`__mmask16`) inner loops and a scalar fallback producing identical
  boolean results (`29/29` bit-identical `.ses` SHA-256).
- **Part (b):** Add opt-in `--portfolio N` (`src/cli.cpp`, `src/router.cpp`, documented in
  `README.md`) launching `N` (`4–8`) deterministic routing variants (distinct fixed net-order /
  schedule seeds) across both CCDs with strict per-attempt expansion budgets and deterministic
  lexicographic winner selection `(0 verifier violations, most routed, fewest vias, shortest length,
  attempt index)`. Default routing (`--portfolio 1` / off) stays byte-identical.

**Tests.** Unit tests comparing AVX-512 SoA vs scalar exact-clearance across randomized edge-case
segments/vias/overflows (`int32`/`int64` exact arithmetic), `29/29` SHA-256 identity for Part (a);
deterministic `--portfolio N` winner selection (`1t == Nt`, `copper_connected()`, `verify_routes()`,
`check_options.py`) and 29-board KiCad 10.0.8 DRC (`0` new violations) for Part (b).

**Kill criterion.** Part (a): **`>= 10%` resolved M2 A/B speedup** across all 29 boards with
`29/29` bit-identical SHA-256 (reject if `< 10%` or unresolved). Part (b): closes **`>= 10`
additional clean KiCad-verified connections** across the 29-board corpus with `0` new DRC and
exact `1t == Nt` determinism (reject if `< 10` clean connections gained).

**Done when.** Each part that passes its kill criterion is merged with tests, `check_options.py`
green, `0` new KiCad 10.0.8 DRC on 29/29 boards, and exclusive-PC M2 records; any part that misses
its kill criterion is closed with its PC measurements recorded.

### Phase P: added on 2026-12-15: next-wave compute and scoped GPU (items 79 to 84, steps MC7–MC10, GPU1–GPU2)

Six staged items (79 to 84), approved by Lee on 2026-12-15 following 3-track Parallel Deep Research
after all six Phase O items (`MC1`–`MC6`, items 73–78) closed. Four items (**79–82**, steps
`MC7`–`MC10` in the `MC · Multicore compute` lane of [NEXT_STEPS.md](NEXT_STEPS.md)) target the
remaining CPU compute ceilings on the dual-96 MiB CCD Ryzen 9 9950X3D2; two items (**83–84**, steps
`GPU1`–`GPU2` in the new `GPU · Scoped GPU compute` lane) define strictly CPU-authoritative,
GPU-advisory RX 9070 XT tracks gated on scaled-board censuses without reviving closed item 19's six
killed fine-grid GPU families ([GPU_SPIKE.md](GPU_SPIKE.md)). All standing gates of
[AGENTS.md](../AGENTS.md) hold on every item: `0` new KiCad 10.0.9 DRC, `1t == Nt` determinism,
exclusive-PC Step M2 timing, `copper_connected()` + verifier tests, and `>= 90%` C++ / `>= 80%`
Python line coverage.

### 79. Parallel, AVX-512, and cached backward-heuristic rekey

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#211` `c88f3d31` and `#258` `713f881e`, Step `MC7` — closed short of kill bar):** Parallel `Q=8` `FineBackwardHeuristic`, monotonic B=4 cache, and SIMD tile relaxation merged behind opt-in `--parallel-astar` in `#211` and qualified under exclusive Step M2 timing on Lee's PC in `#258` ([evidence](../bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)): **`MISSES KILL BAR`** (`2/2` `.ses` SHA-256 bit-identical; `coldfire +8.57%` not resolved; `video -5.11%` not resolved, `endgame + second_chance` `-8.48%` vs `>= 20%`). Retained as harmless opt-in infrastructure behind `--parallel-astar` with zero default-mode impact.

**Why.** Step MC5 (`#200`, item 77) accelerated pure single-net A* by `2.57×–3.23×` inside one CCD
on solo `>= 100K`-expansion searches, exposing the remaining serial Amdahl wall: `CoarseHeuristic
(B=4)` and `FineBackwardHeuristic` rekey accounts for **`29.9%–34.6%`** of total wall time on
`video` and `kit-dev-coldfire-xilinx_5213` solo `>= 100K` searches, capping total solo search
speedup at `~2.05×–2.08×` even with `3.2×` faster A*.

**Do.**
- Parallelize the exact direction-free (`bend_cost == 0`) backward-heuristic build in
  `src/heuristic.hpp`, `src/router_search.cpp`, and `src/parallel_astar.hpp` using `Q=8`
  single-CCD (or dual-CCD when warranted) sharded ownership with an Orionet-style admissible
  stopping bound, guaranteeing exact bit-identical heuristic tables across thread counts.
- Prototype destination-owned AVX-512 active-tile relaxation inside `32×32` coarse/fine tiles (with
  runtime CPUID/`XGETBV` dispatch and scalar fallback) to vectorize inner relaxation waves, including
  evaluating `metalrouter`'s segmented `(min,+)` horizontal prefix scan adapted to 16-lane Zen 5
  AVX-512 inside active `32×32` backward-heuristic tiles.
- Implement monotonic-tightening admissible field caching across rip-up retries so unchanged board
  regions avoid redundant full backward rebuilds while never overestimating true shortest-path cost.

**Tests.** Exact table equality tests comparing serial vs parallel/AVX-512/cached backward
heuristics (`1t == 8t == 16t`), admissibility verification (`h(n) <= true_cost(n)`),
`copper_connected()`, `verify_routes()`, and exclusive-PC Step M2 interleaved A/B on `video` and
`kit-dev-coldfire-xilinx_5213` solo `>= 100K` searches (plus 29-board DRC regression).

**Kill criterion.** **`>= 2.0×` faster backward-heuristic build** (or **`>= 20%` total solo
`>= 100K` search wall-time reduction** on top of MC5) on both `video` and
`kit-dev-coldfire-xilinx_5213`, with `1t == 8t == 16t` bit-identical output and `0` new KiCad
10.0.8 DRC. Reject and record the PC figures if build speedup misses both bars.

**Done when.** Parallel/AVX-512/cached backward-heuristic rekey merges meeting the kill criterion
with `1t == 8t == 16t` bit-identity, `0` new KiCad 10.0.8 DRC across all 29 boards, and exclusive
M2 PC measurements recorded (or is closed as a measured no-go with its PC data).

### 80. Two-CCD spatial job ownership (ForkGraph pattern) and 8/10-lane AVX-512 neighbor generation

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#213` `4b9bb85c` and `#258` `713f881e`, Step `MC8` — closed short of kill bar):** Two-CCD spatial job ownership (`ForkGraph` pattern via `GetLogicalProcessorInformationEx(RelationCache)`) merged in `#213` and qualified across all 8 KiCad demos under exclusive Step M2 timing on Lee's PC in `#258` ([evidence](../bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)): **`MISSES >= 8% KILL BAR`** (`8/8` `.ses` SHA-256 and expansion bit-identical; `0/8` resolved faster; `video -2.72%`, `coldfire -6.59%`, 8-demo median sum `-3.72%`). Reconciling `tools/ab_bench.py --pin-main-cpu` with MC8's `ScopeMainPin` / CCD worker masks sits in item 89.

**Why.** On the Ryzen 9 9950X3D2 (two symmetric 8-core / 96 MiB 3D V-Cache CCDs), `--wide-batch`
negotiation and `layer-change reroute` currently schedule jobs from a flat queue across all 32
logical CPUs without spatial CCD locality, causing cross-CCD Infinity Fabric reads of shared board
regions and tile caches. Independently, each A* pop still evaluates its 8 planar + 2 via neighbor
candidates serially inside the shipped base-16 inline-min `RadixHeap` loop.

**Do.**
- Discover the symmetric dual-96 MiB CCD processor masks at runtime via
  `GetLogicalProcessorInformationEx(RelationCache)` (with graceful fallback on non-Windows or
  single-CCD hosts), and spatially partition `--wide-batch` negotiation and `layer-change reroute`
  waves into two CCD-local job domains (ForkGraph pattern) in `src/router_negotiate.cpp` and
  `src/router_cleanup.cpp`, keeping logical wave boundaries and canonical commit order untouched
  so all 29 boards remain `100%` SHA-256 bit-identical.
- Screen single-pop 8/10-lane AVX-512 neighbor candidate generation in `src/router_search.cpp`
  (cost/bounds/legality pre-screening fed into the shipped inline-min `RadixHeap`, with runtime
  dispatch and scalar fallback), keeping only what resolves faster under exclusive Step M2 timing.

**Tests.** Unit tests for CCD topology discovery fallback, spatial partitioning invariants, and
AVX-512 vs scalar neighbor parity; `29/29` exact `.ses` SHA-256 and expansion bit-identity
(`1t == 8t == 16t == 32t`), `0` new KiCad 10.0.8 DRC, and exclusive-PC Step M2 interleaved A/B on
`video`/`ulx3s` `--wide-batch` (plus `4×` tiled `video` screen when available).

**Kill criterion.** **`>= 8%` resolved Step M2 interleaved speedup** on `video` / `ulx3s`
`--wide-batch` (and `4×` tiled `video`), with **`29/29` SHA-256 bit-identity** and `0` new KiCad
10.0.8 DRC. Drop any sub-component that fails to resolve faster.

**Done when.** Two-CCD spatial job ownership (and AVX-512 neighbor generation if kept) merges
meeting `>= 8%` resolved speedup with `29/29` bit-identity and `0` new DRC, or closes as a measured
no-go with exclusive M2 PC figures recorded.

### 81. Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals

**Status:** in progress

**18 December 2026, [integration results](../bench/sweeps/2026-12-18_item81-endgame/README.md).**
All 29 default sessions matched item 98. KiCad 10.0.9 confirmed 6,745 of 7,523 connections
in `pc/0032` and `krt-boards/0025`. With RND, all 29 boards kept the same counts and
28 kept the same session. Neither run added a DRC violation.

**Work left on 18 December 2026.** Keep `--rnd-decompose` and `--parallel-endgame` off by default.
The revised order recovered the five losses on the standard boards. It also gave up 13 gains
on seven boards. The synthetic boards still fail the test for lost connections.

1. Trace the first change to copper on synthetic `video-8x`, including each reverse clearance
   retry. The parallel endgame alone loses three connections without any portals.
2. Find why the portals lose seven connections on synthetic `video-4x` with global routing.
   Route and join the independent copper fragments. Check clearance and connectivity at each join.
3. Repeat the 29 boards and both synthetic cases. Check for zero lost connections, zero new
   DRC violations and identical sessions at 1, 8 and 16 threads. Then test the 1.5× target
   on both synthetic boards in an exclusive PC session. Record the results even if the target fails.

**2026-12-17, [PR #267](https://github.com/lfarrand/hyperroute/pull/267).**
The [traces and checks](../bench/sweeps/2026-12-17_mc9-wave-losses/README.md) separate the order of the commits from the deferred conflicts.
Only `interf_u` had a deferred conflict in the old endgame.
The old waves changed the commit order on all three boards.
Commit `80d40080` restored the serial priority and recovered all five connections.
It lost two connections on `fb_t2q_human`.

The control on that board matched all 47 endgame decisions.
The default second chance restored both connections and the default session.
Commit `672b6319` keeps the copper constant across all spatial waves in a second chance batch.
The router checks and commits the results in batch order.

At 16 requested threads, RND matched the default connection counts on all 29 benchmark boards.
KiCad 10.0.9 found zero new violations. The session hashes matched the default on 28 boards.
The new order also lost the 13 gains from the old waves on seven boards.
Only the RND session on `interf_u` differed from the default. It used three fewer vias.

With global routing and the default endgame, the portals cost seven connections on synthetic `video-4x`.
The old waves with those portals lost another 51.
The new waves matched the default endgame session with portals.
The combination of RND and global routing still fails the quality requirement at 5,513 against 5,520 connections.

Without global routing, the revised RND run completed 5,653 of 5,832 connections at 16 threads.
The default completed 5,650. KiCad 10.0.9 found zero new violations.
On synthetic `video-8x`, RND completed 11,194 of 11,664 against 11,197 by default.
KiCad 10.0.9 found zero new violations. Both the router and KiCad counted a loss of three.
This fails the quality requirement without portal guidance.

The [phase data](../bench/sweeps/2026-12-17_mc9-wave-losses/split-changes.json) show equal work before the endgame.
The first different commit on `video-8x` remains unknown.
Both switches stay off by default. The shared PC cannot supply an exclusive speed test.

**Check against C10 at `2b7a1377`.**
The [repeat at `1298b516`](../bench/sweeps/2026-12-17_mc9-wave-losses/c10.json) kept all eight additional C10 connections.
KiCad 10.0.9 counted 6,743 of 7,523 connections in each set with zero new violations.
RND matched the default counts on all 29 boards and the sessions on 28.
The 24 small determinism checks passed at 1 and 32 threads.

**Check against item 172 at `b8630592`.**
The [repeat at `509c8294`](../bench/sweeps/2026-12-17_mc9-wave-losses/v172.json) kept both additional connections on Glasgow.
KiCad 10.0.9 counted 6,745 of 7,523 connections in both sets and found zero new violations.
RND matched all 29 default counts and 28 default sessions.

**Synthetic split checks on 18 December 2026 at `509c8294`.**
The [new comparisons](../bench/sweeps/2026-12-17_mc9-wave-losses/split-v172.json) show a gain of nine on synthetic `video-4x` with RND alone.
The earlier gain was three. Recovery after via reduction added six connections.
With global routing, RND still lost seven. On synthetic `video-8x`, RND alone still lost three.
After item 172, the router and KiCad 10.0.9 both counted three opens on `T08_+5V`.
The earlier router counted four.

RND sessions matched across 1, 8 and 16 requested threads on each synthetic board.
The router used at most nine workers on the smaller board and eight on the larger one.
KiCad 10.0.9 found zero new violations. The quality check still fails.
The first different commit on synthetic `video-8x` and the cause of the portal losses need further investigation.
The router does not yet route and join independent copper fragments.

**Check against item 97 at `617713f7`.**
The [repeat at `51cc898c`](../bench/sweeps/2026-12-17_mc9-wave-losses/v97.json) kept all 29 RND sessions from `509c8294`.
RND matched all 29 default counts and 28 default sessions.
KiCad 10.0.9 counted 6,745 of 7,523 connections in both sets and found zero new violations.

**Check after items 91, 173 and 105 at `9ae50b88`.**
The [repeat at `62696d29`](../bench/sweeps/2026-12-17_mc9-wave-losses/v91.json) checked each switch alone on all 29 boards.
The parallel endgame alone matched the RND session on each board.
Both switches together gave the same sessions on the three boards from #262 and `fb_t2q_human`.
KiCad 10.0.9 found zero new violations in all 62 runs.

In the [nine synthetic runs](../bench/sweeps/2026-12-17_mc9-wave-losses/split-v91.json), the parallel endgame alone matched the RND sessions without global routing.
It lost the same three connections on synthetic `video-8x` with zero regions and zero portals.
The tree changed the search work. A trace of each commit must still identify the first change to the copper.
Global routing with RND still lost seven connections on synthetic `video-4x`. All nine runs had zero new violations.

**Check after items 100 and 101 at `d3527a1a`.**
At `2e4c9978`, the [four RND checks](../bench/sweeps/2026-12-17_mc9-wave-losses/sync81.json) matched their sessions and counts at `62696d29`.
KiCad 10.0.9 found zero new violations.

**PR review (2026-12-17).** Before another timing run, trace the first deferred wave that loses a connection on each of the three real boards in #262. Isolate the additional portal losses on synthetic `video-4x`. Retest any fix on all 29 boards and the split cases below. Keep both switches opt-in.

**2026-12-17, [PR #262](https://github.com/lfarrand/hyperroute/pull/262) fails the no-loss criterion.**
The [PC results at `142c894f`](https://github.com/lfarrand/hyperroute/blob/142c894f8ee2a49cb7c1ea8d24c53899bd4458c9/bench/sweeps/2026-12-16_mc9-rnd-switches/README.md)
show unchanged defaults on all 29 boards, zero new KiCad 10.0.9 DRC violations in 151 runs and
94 matching determinism checks. Each opt-in setting loses one connection on `interf_u`, one on
`kit-dev-coldfire-xilinx_5213` and three on `orangecrab_ext_pll`. None of the 29 boards is large
enough to trigger a region split. On synthetic `video-4x`, which does split, RND alone or with parallel endgame loses
19 connections and parallel endgame alone loses 25. With global routing, adding RND loses 58
against global routing alone. These are functional results from a PC in use. They establish a
no-go for these settings even without timing. PR #262 did not include the original KiCad 10.0.8
check or `video-8x`. Item 81 remains in progress. Both switches remain off by default.

**Review note (2026-12-16, `main` = `d59a3ce9`).** The options `rnd_decompose` and `parallel_endgame` (`include/kr/router.hpp`) have no command-line switch: `src/cli.cpp` names neither. No RND timing is under `bench/sweeps/`. The review called for both switches, KiCad DRC on all 29 boards and `1t == Nt` before any Step M2 timing.

**Progress (2026-12-16, PRs `#228` `13e3c5ff`, `#232` `59f4e238`, and `#245` `9f347dd3`, Step `MC9`):** Fixed-tree RND spatial decomposition and exact-clearance portals (`#228`), paged-scratch worker-count cap and hysteresis soft-page-fault churn fix (`#232`), and RND portal wiring into `global_router` + deterministic parallel endgame waves (`#245`) are all merged.

**Why.** As boards scale to `4×`/`8×`/`16×` tiled `video` (Step S14, item 31 — now closed `done 2026-12-15`), long board-spanning and multi-terminal nets cross multiple regions and serialize `--wide-batch` waves because their bounding boxes overlap too many regional nets to run concurrently. Step S14's `video-16x` (`23,328` connections) telemetry (PR #205) makes `MC9` the highest-leverage scaled-board target — prioritized ahead of item 83 (`GPU1`): **serial `endgame + second_chance` accounts for `60.8%–70.6%` of `16×` router time**, and the `2 GiB` `--max-scratch-mb` heuristic throttles workers **`16 -> 7`** even though MC3b paged slabs use only `701 MiB` (`53K–81K` `slab_frees`). Alongside fixed-tree RND, item 81 therefore also attacks serial `endgame + second_chance` concurrency and fixes the paged-scratch worker cap to size against actual slab working set rather than flat per-worker estimates.

**Do.**
- Inspired by Kos/Stojilovic/Betz (ICFPT 2024), Region-Based Net Decomposition (FPGA 2026), and
  ParaDRo's fixed-tree determinism rule, build a fixed, thread-count-independent spatial region tree
  in `src/global_router.cpp`, `src/router_negotiate.cpp`, and `src/router_search.cpp`.
- Split long multi-terminal and board-spanning nets across region boundaries at
  exact-clearance-verified portal pads/vias so in-region fragments route concurrently across both
  96 MiB CCDs, then stitch portals deterministically with zero illegal copper or dangling stubs.
- Gate behind an opt-in flag or size threshold calibrated against Step S14's tiled-`video` census
  so smaller boards pay zero split/merge overhead.

**Tests.** Synthetic multi-region crossing fixtures verifying portal legality, stitch continuity
(`copper_connected()` + `verify_routes()`), and exact `1t == 8t == 16t` determinism; full Step S14
`4×`/`8×` tiled `video` end-to-end timing (including split, portal selection, routing, and merge)
and KiCad 10.0.9 DRC across all tested boards.

**Kill criterion.** **`>= 1.5×` end-to-end speedup over `--wide-batch`** on Step S14's `4×`/`8×`
tiled `video` (including split/portal/merge overhead), **`0` new KiCad 10.0.9 DRC**, **`<= 0`
routed connection loss**, and **`1t == 8t == 16t` bit-identical** output. Close as no-go if portal
overhead or quality loss breaks the bar.

**Done when.** Fixed-tree RND merges meeting `>= 1.5×` on `4×`/`8×` tiled `video` with `<= 0`
routed loss, `0` new DRC, and `1t == 8t == 16t` determinism (or closes with recorded PC figures).

### 82. uProf IBS miss profile, conditional manual AMAC state machine vs SMT, and bounded deterministic CP-SAT / UNSAT-core conflict repair

**Status:** in progress

**18 December 2026, [repeat after item 81](../bench/sweeps/2026-12-18_item82-conflict-repair/README.md).**
All 29 default sessions matched item 81 in `pc/0033` and `krt-boards/0026`.
With joint repair, KiCad 10.0.9 counted 6,747 of 7,523 connections, up from 6,745.
The gains were on `StickHub` and `fb_t2q_human`. No net lost a connection.
Neither run added a DRC violation.

**Work left on 18 December 2026.** Track B passed the repair checks. Keep
`--conflict-repair` off by default. Track A still needs the following measurements.

1. Reserve an exclusive PC session. Use AMD uProf IBS to measure L2, L3 and DRAM stalls
   on `video` and the synthetic `video-4x` and `video-8x` boards.
2. If DRAM stalls account for at most 25% of active search cycles, file the profile and
   close Track A without an AMAC prototype.
3. Above 25%, test an allocation-free AMAC prototype against sequential search at 16 threads
   and SMT at 32 threads under the M2 protocol. Keep it only if it beats both and preserves
   the session bytes on all 29 boards. File the measurements and decision in `bench/sweeps/`.

**Progress (2026-12-17, PR #271).** The new `--conflict-repair` option calls the solver from
`src/router_repair.cpp`. The router uses minimal UNSAT cores to select nets for new routes.
It checks exact clearance and physical connectivity at SES resolution before each commit.
A synthetic case with five blockers gains the last connection. A keepout prevents the gain in the second case.
Both cases give the same session with one and four threads.
Lee specified KiCad 10.0.9 for all new checks on 17 December 2026.
The [29-board check](../bench/sweeps/2026-12-17_mc10-conflict-repair/README.md) found zero new DRC violations and no losses.
The pass closed `/U7D-` on `StickHub` and `/DDR3 16x1/SDQ2` on `fb_t2q_human`.
The total rose from 6,735 to 6,737 of 7,523 connections.
The other 27 sessions match the ledger byte for byte.
One and eight threads gave identical sessions and work counts on all 29 boards.
The C10 repeat reached 6,745 of 7,523 connections, up from 6,743.
After item 172, joint repair increased that total from 6,745 to 6,747.
The 18 December 2026 repeat after item 97 matched all 29 sessions and work counts from item 172.
The repeat after item 105 also matched.
All five runs closed the same two connections with zero new KiCad 10.0.9 DRC violations.
Track B meets its target. Joint repair stays optional.
Track A needs an exclusive PC slot. Only an IBS result above 25% DRAM stalls permits an AMAC prototype.

**Review note (2026-12-16, `main` = `d59a3ce9`).** Track B is a library that nothing calls: `conflict_sat` is used only by `src/conflict_sat.cpp`, its header and two test files, and `src/router_repair.cpp` does not include it. No Track B evidence is under `bench/sweeps/`. What remains: wire Track B into repair behind an option, with 29-board DRC and PC evidence, and all of Track A.

**Progress (2026-12-16, PR `#229` `8567a786`, Step `MC10`):** Track B (bounded deterministic conflict-zone CDCL solver & minimal UNSAT core in `src/conflict_sat.cpp`) is merged as a library. Remaining work includes the call from `src/router_repair.cpp` and Track A (AMD uProf IBS L2/L3/DRAM miss profiling on Lee's Ryzen 9 9950X3D2 and conditional manual AMAC vs 32T SMT verdict).

**Why.** Two distinct frontiers remain once dual-CCD locality (`MC8`, item 80) is in place:
(1) on large boards whose working sets exceed the 96 MiB per-CCD 3D V-Cache, DRAM latency stalls
inside `search_window_impl` may bottleneck core throughput, where an allocation-free manual
Asynchronous Memory Access Chaining (AMAC / `GastCoCo`-style software prefetch + 2–4 contexts/core)
state machine could hide memory latency better than 32T SMT — or hardware counters may prove L3
already absorbs misses; and (2) small, tightly coupled 5–20-net conflict zones (e.g., Step C4/C5
stubborn opens) defeat greedy net-by-net rip-up where minimal UNSAT-core (`SATRoute`) and bounded
deterministic CP-SAT repair can find joint legal re-routings.

**Do.**
- **Track A (uProf IBS + conditional AMAC vs SMT):** Profile L2/L3/DRAM miss stalls on Lee's Ryzen
  9 9950X3D2 (`video` and `4×`/`8×` tiled `video`) with AMD uProf Instruction-Based Sampling (IBS).
  Only if DRAM stalls exceed **`25%`** of active search cycles, prototype an allocation-free manual
  AMAC state machine (`src/router_search.cpp`, 2–4 search contexts/core with explicit prefetch) and
  benchmark it head-to-head against both sequential `16t` and `32t` SMT under exclusive Step M2
  timing; if DRAM stalls sit `<= 25%`, record the IBS profile and close Track A as NO-GO.
- **Track B (bounded deterministic CP-SAT / UNSAT-core conflict repair):** Evaluate minimal
  UNSAT-core extraction (`SATRoute` pattern) feeding a bounded, strictly deterministic
  (`interleave_search` / fixed-seed single-order) CP-SAT local conflict-zone solver (`5–20` nets)
  in `src/router_repair.cpp`, with every proposed multi-net solution certified by HyperRoute's
  exact continuous clearance verifier and `copper_connected()` before commit.

**Tests.** Exclusive-PC uProf IBS counter report and M2 A/B (`AMAC` vs `16t` vs `32t` SMT, `29/29`
bit-identity) for Track A; synthetic coupled-conflict fixtures, `copper_connected()`,
`verify_routes()`, `1t == Nt` determinism, and KiCad 10.0.9 DRC across all 29 boards for Track B.

**Kill criterion.** Track A: AMAC must beat **both** sequential `16t` and `32t` SMT end-to-end
with `29/29` bit-identity (otherwise close NO-GO, or close immediately if IBS DRAM stalls `<= 25%`).
Track B: CP-SAT / UNSAT-core repair must close stubborn coupled opens on benchmark boards with `0`
new KiCad 10.0.9 DRC and strict `1t == Nt` determinism within a bounded search budget.

**Done when.** Both Track A (kept AMAC or IBS-backed NO-GO) and Track B (kept certified conflict
repair or recorded NO-GO) are verified on Lee's PC with full evidence filed under `bench/sweeps/`.

### 83. CPU-authoritative bulk GPU conflict-graph corridor/track MIS assignment and candidate scoring (RX 9070 XT)

**Status:** in progress

**PR review (2026-12-17).** If the CPU evidence warrants Phase 2, select the discrete `gfx1201` adapter by capability as proposed in #230. Do not assume that HIP device zero or any fixed ordinal selects it. Record the selected device and exercise a host with two adapters.

**Review note (2026-12-16, `main` = `d59a3ce9`).** `gpu_mis` is used only by its own source and test: negotiation does not call it. Use the item 81 timing to decide whether bulk conflict batches now dominate, as specified below.

**Progress (2026-12-16, PR `#230` `48965497`, Step `GPU1`):** Phase 1 (S14 batch census & CPU-authoritative bulk conflict-graph MIS engine) is merged. Remaining: Phase 2 RX 9070 XT advisory kernel prototype and exclusive Step M2 evaluation after item 81 (`MC9`) `4×–16×` timing completes.

**Why.** Plan item 19 (`#118`, `#133`, [GPU_SPIKE.md](GPU_SPIKE.md)) proved and permanently killed
six fine-grid GPU routing families on today's boards (wavefront A*, GAMER, rasterized clearance,
Vulkan ray-query clearance, congestion warm-start, and embedded-geometry oracles). Step R2 (`#176`)
confirmed per-decision gridless batches are only `7–11` candidates on today's demos. However,
3-track Parallel Deep Research identified one distinct, untested GPU regime: **bulk multi-net
conflict-graph Maximum Independent Set (MIS) corridor/track assignment and candidate scoring**
(`GTA` / `InstantGR` MIS pattern) when large scaled boards (`4×–16×` tiled `video` from Step S14,
item 31) generate **`>= 2,048` simultaneous candidates** per wave.

**Do.**
- **Strict architectural contract:** CPU-authoritative, GPU-advisory only. All GPU dispatches stay
  under `<= 2 s` Windows WDDM TDR chunks, use integer/fixed-point scoring for cross-run stability,
  and return advisory candidate ranks/independent sets to the CPU, which performs canonical
  tie-breaking, exact continuous clearance verification, and KiCad DRC compliance. **Never revive
  any of the 6 killed fine-grid GPU families of closed item 19.**
- **Step S14 census update (2026-12-15, PR #205 — item 31 now `done`):** Pass-1 `--wide-batch`
  concurrency crosses the `>= 2,048` candidate threshold on `video-8x` (**`2,968`** pass-1 nets) and
  `video-16x` (**`5,936`** pass-1 nets; `1,038–1,225` avg nets/batch across 77 batches), while
  negotiation itself is compressed to `12.8%–20.0%` of `16×` router time and **`60.8%–70.6%`** sits
  in serial `endgame + second_chance` (with `2 GiB` scratch capping `16 -> 7` workers despite
  `701 MiB` paged slabs). Because CPU-side `MC9` (item 81) attacks the dominant `60.8%–70.6%` serial
  wall directly, **`MC9` is prioritized ahead of `GPU1`**.
- If `MC9` reduces serial `endgame + second_chance` enough that bulk conflict-graph batches dominate,
  prototype the RX 9070 XT bulk conflict-graph MIS / candidate-scoring kernel (`CMakeLists.txt`
  optional GPU build off by default, `src/router_negotiate.cpp` advisory hook)
  and measure full end-to-end wall time (including PCIe transfer, synchronization, exact CPU
  verification, and KiCad DRC) against 16-core CPU `--wide-batch` under exclusive Step M2 timing.

**Tests.** Unit tests comparing CPU-authoritative commit invariants with adversarial/permuted
advisory GPU scores, `copper_connected()`, `verify_routes()`, `1t == 16t` determinism, `0` new
KiCad 10.0.9 DRC, and exclusive-PC Step M2 interleaved A/B on `video` and `8×`/`16×` tiled `video`.

**Kill criterion.** End-to-end wall time (including all host-device sync and exact verification)
must reach **`< 49.5 s`** (`>= 10%` below `55 s` 16C CPU `--wide-batch`) on `video`, **OR
`>= 1.25×` end-to-end speedup** over 16C CPU `--wide-batch` on `8×`/`16×` tiled `video`, with `0`
new KiCad 10.0.9 DRC and `1t == 16t` identical output; otherwise record **NO-GO** immediately.

**Done when.** Either the CPU-authoritative bulk GPU MIS/scoring path merges meeting its kill
criterion with `0` new DRC and `1t == 16t` determinism (opt-in build, CPU default unchanged), or
the census/prototype is recorded cleanly as **NO-GO** with exclusive PC evidence under `bench/sweeps/`.

### 84. Batched GPU dense BGA escape and multi-layer assignment macros (RX 9070 XT)

**Status:** in progress

**Progress (2026-12-17, Step `GPU2`).** PR #243 added the CPU library.
The [synthetic Phase 2 screen](../bench/sweeps/2026-12-17_gpu2-synthetic/README.md) used the RX 9070 XT with `KR_GPU2_SCREEN=ON`.
The CPU checked every HIP score. Copper and layer assignments matched at 1 and 16 threads with and without HIP.
KiCad 10.0.9 found zero new errors and zero opens on each 300-net board.
The 5,000-net carrier passed all 10,000 escape checks and all layer assignments. Its exits still need connections between arrays.

The production router does not call these kernels. The full routing comparison needs exclusive Step M2 tests.
The real carriers still need item 5 (`W4`). The screen gives no speed result or go/no-go decision.

**Why.** Future 8–16-layer multi-BGA server and FPGA carrier boards (`>= 5,000` nets, after item 55's
directional escape lanes and Lee's larger boards in item 5) spend large macro-level combinatorial
effort enumerating dense multi-BGA escape patterns and global multi-layer assignments — a structured,
highly parallel macro stage distinct from fine-grid maze search.

**Do.**
- Under the same **strict CPU-authoritative, GPU-advisory contract** as item 83 (`<= 2 s` WDDM TDR
  chunks, fixed-point scoring, CPU canonical tie-break + exact continuous clearance + KiCad DRC),
  prototype GPU-batched dense multi-BGA escape candidate evaluation (`CERT` GLSVLSI 2026 pattern)
  and performance-driven multi-layer assignment (`GAP-LA`) macros on the RX 9070 XT (`src/router_escape.cpp`,
  optional `CMakeLists.txt` GPU target off by default).
- Benchmark end-to-end macro + full routing wall time against multi-threaded 16C CPU escape and
  layer assignment on multi-BGA carrier boards (including synthetic/real 8–16-layer BGA stress cases).

**Tests.** Check escape legality on synthetic dense multi-BGA boards. Use `copper_connected()`
and `verify_routes()`. Check that the CPU gives identical results at `1t` and `Nt`.
Use KiCad **10.0.9** for item 84 (Lee, 2026-12-17). Require zero new DRC violations.
Compare the GPU with multithreaded CPU escape and layer assignment in an exclusive Step M2 A/B test.

**Kill criterion.** Require **`>= 1.5×` end-to-end speedup** over multithreaded CPU escape and
layer assignment on multi-BGA boards. Require at least the same escape completion, **zero new
KiCad 10.0.9 DRC violations**, and deterministic output. If the measured results fail these
requirements, record **NO-GO**.

**Done when.** Either the GPU-advisory dense BGA escape / layer-assignment macro path merges meeting
`>= 1.5×` speedup with `>=` escape completion, `0` new DRC, and deterministic output, or closes as
a measured **NO-GO** with exclusive PC evidence under `bench/sweeps/`.

### Phase Q: added on 2026-12-15: live UX, resilience, and soft via renegotiation (items 85 to 87, steps P5, P6, C12)

Three clean-room items (85 to 87) audited on 2026-12-15 from `parisxmas/fastroute` and
`melihkarakelle/metalrouter` (all implemented from scratch in HyperRoute under AGPL-3.0-or-later,
preserving `0` new KiCad 10.0.8 DRC, `1t == Nt` determinism, and `>= 90%` C++ / `>= 80%` Python
line coverage).

### 85. Live browser routing viewer (`--live[=PORT]`)

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#207` `6014c36e`, Step `P5`):** Embedded zero-dependency `127.0.0.1` HTTP/SSE live browser routing viewer (`--live[=PORT]`) merged with live traces/airlines, pass charts, layer toggles, net highlight, interactive Stop-keep-best, loopback tests, and bit-identical `.ses` output. Intermittent Windows Slowloris test-deadline flake tracked in item 97.

**Why.** On multi-minute boards (`video`, `haasoscope_pro_max_test`, tiled `video`), CLI users
currently see only periodic text counters until routing finishes. A zero-dependency local browser
viewer (`--live[=PORT]`) lets the designer watch traces, airlines, and pass convergence live,
inspect individual layers or nets, and interactively click **Stop (keep best result)** when the
current pass is already good enough — while guaranteeing bit-identical routing output with or
without `--live`.

**Do.**
- Add an opt-in `--live[=PORT]` flag in `src/cli.cpp` and a read-only pass-snapshot hook in
  `src/router.cpp` backed by a minimal, zero-dependency local HTTP + Server-Sent Events (SSE)
  server bound strictly to `127.0.0.1` (ephemeral port when `PORT` is omitted).
- Stream compact pass snapshots (board outline, pads, routed segments/vias by layer, open
  airlines, and pass/conflict/via/expansion charts) to a self-contained HTML5 Canvas page with
  layer visibility toggles, net search/highlight, pan/zoom, and an interactive **Stop (keep best
  result)** button wired to the router's existing deterministic cancel path.
- Ensure snapshot serialization runs off the A* hot loop (pass boundaries / throttled snapshots)
  and never mutates routing state, random seeds, or tie-breakers.

**Tests.** Loopback HTTP/SSE unit tests verifying snapshot JSON schema, layer/net payloads,
interactive Stop trigger (returning a valid best-so-far session), `0` port leak on exit,
bit-identical `.ses` SHA-256 and expansions with `--live` on vs off across `1t` and `Nt`, and
`tools/check_options.py`.

**Done when.** `--live[=PORT]` opens a working zero-dependency local browser viewer showing live
traces, airlines, pass charts, layer toggles, net highlight, and interactive Stop (keep best),
with bit-identical `.ses` output vs non-`--live` runs on all 8 demos and `0` new KiCad 10.0.8 DRC.

### 86. Best-so-far checkpoints, signal-safe graceful stop (`Ctrl+C`/`SIGTERM`), long-pass watchdog, and `--initial-session` resume

**Status:** done 2026-12-16

**Closeout (2026-12-16, PR `#209` `06a74542`, Step `P6`):** Atomic best-so-far `.ses` checkpoints, signal-safe `SIGINT`/`SIGTERM` flush, 30 s active stage/net progress watchdog, and `--initial-session` resume merged with full unit and KiCad round-trip tests and byte-identical default runs when unused.

**Why.** Long runs that are interrupted by `Ctrl+C`, `SIGTERM`, a power event, or a timeout should
never lose an already-converged best board, and designers iterating on hard boards benefit from
resuming directly from a saved `.ses` checkpoint (`--initial-session`) instead of starting cold.

**Do.**
- Add atomic best-so-far `.ses` checkpointing (`write temp + rename`) in `src/ses_writer.cpp` and
  `src/router.cpp` after escape/fanout and after every strictly improving pass (ranked by routed
  count, conflict count, and vias), gated cleanly so default non-checkpointed benchmark runs keep
  identical I/O overhead when disabled or configured via `--checkpoint`.
- Install a signal-safe `SIGINT` / `SIGTERM` handler in `src/cli.cpp` that sets an atomic stop flag
  checked at deterministic pass/net boundaries and flushes the best-so-far valid session cleanly
  before exit (never corrupting the output file).
- Add a 30-second stderr watchdog heartbeat reporting the active stage, pass, and net whenever a
  long phase runs quietly, and add `--initial-session FILE` to seed existing valid routes from a
  previous `.ses` and continue negotiation/repair/cleanup deterministically.

**Tests.** Unit tests for atomic temp-file replacement, simulated `SIGINT`/cancel flush producing a
valid DRC-clean `.ses` with `copper_connected()`, watchdog format/threshold checks (clock-injected,
no wall sleep in tests), `--initial-session` round-trip resume producing `0` new KiCad DRC and
`1t == Nt` determinism, and `tools/check_options.py`.

**Done when.** Atomic checkpoints, signal-safe `Ctrl+C`/`SIGTERM` best-board flush, 30 s active
stage/net watchdog, and `--initial-session` resume merge with full unit + KiCad round-trip tests,
`0` new KiCad 10.0.8 DRC, and byte-identical default runs when unused.

### 87. Soft high-via-cost renegotiation (`2.5×`/`1.6×`), mid-negotiation unroutable pruning, and bad-pass rollback

**Status:** done 2026-12-16

**Closeout (2026-12-16, PRs `#226` `405da094` and `#258` `713f881e`, Step `C12`):** Opt-in `--via-renegotiate`, `--prune-unroutable`, and `--pass-rollback` merged in `#226` and qualified across all 29 boards × 4 configs (`116` KiCad `10.0.9` round-trips, `0/116` DRC, `6/6` `1t == 32t` PASS) plus interleaved M2 timing on `coldfire` and `video` in `#258` ([evidence](../bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)): `--via-renegotiate` **DROP** (`0/41` commits, `+3.08%` exp); `--pass-rollback` **PROMOTE CANDIDATE** (`+7` on `haasoscope_pro_max_test`, `0/29` regressions, `+0.14%` exp via end-of-negotiation best-snapshot settlement); `--prune-unroutable` **KEEP as opt-in** (`+12` net, `orangecrab_ext_pll -8`, `+8.01%` exp); combined **DO NOT BUNDLE**. Cleanup/promotion follow-ups sit in item 94.

**Why.** Two clean-room improvements from `metalrouter` and `fastroute` address post-negotiation
via count and mid-negotiation wasted expansions on dense/impossible boards:
1. Post-negotiation multi-net **soft high-via-cost renegotiation** (`metalrouter` pattern): some
   via clusters cannot be removed one net at a time (item 16), because two crossing nets must
   swap layers together; a bounded soft pass re-routing via-bearing connections at `2.5×` via cost
   (falling back to `1.6×` if `2.5×` loses connections or adds conflicts) removes coupled via pairs
   while keeping the result only on strict improvement.
2. Mid-negotiation **unroutable pruning and bad-pass rollback** (`fastroute` pattern): nets that
   fail even on an empty/solo board waste negotiation passes; skipping proven solo-unroutable nets
   after 2 consecutive failures, capping whole-net rip-up cascades per failing connection, and
   rolling back any negotiation pass whose conflict/unrouted count explodes saves expansions and
   stabilizes convergence.

**Do.**
- Implement bounded post-negotiation soft high-via-cost renegotiation in `src/router_cleanup.cpp` /
  `src/router_negotiate.cpp`: target via-bearing connections with `2.5×` via cost (fallback `1.6×`),
  committing only when `routed >= best`, `vias < best`, `conflicts == 0`, and `0` new DRC.
- Implement deterministic mid-negotiation guards in `src/router_negotiate.cpp`: solo-board
  unroutable early-skip after 2 failures, a deterministic cap on whole-net rip-up cascade per
  failing connection, and per-pass explosion rollback restoring the best prior pass state.
- Measure both sub-components cleanly (separately and combined) across all 29 benchmark boards on
  Lee's PC under the Step M2 protocol (after Step `S8` / item 64 lands) and keep only what improves
  vias or speed with `>=` routed counts and `0` new KiCad 10.0.8 DRC.

**Tests.** Synthetic crossing-net via-swap fixture verifying coupled via elimination (`vias < best`,
`copper_connected()`, `verify_routes()`), synthetic impossible-net fixture verifying early-skip
after 2 failures without breaking routable neighbors, rollback restoration test, `1t == Nt`
determinism, and 29-board KiCad 10.0.8 DRC + exclusive Step M2 PC qualification.

**Done when.** Soft `2.5×`/`1.6×` via renegotiation and mid-negotiation unroutable pruning /
bad-pass rollback are measured on all 29 boards on Lee's PC with `0` new KiCad 10.0.8 DRC,
`1t == Nt` determinism, and proven via reduction or expansion savings with no routed regression
(or any sub-component that fails its bar is recorded and dropped cleanly).

### Phase R: added on 2026-12-16: pre-ship hardening, packaging and follow-ups from PRs #1–#252 (items 88 to 97)

Ten grouped items capturing every remaining undone "What I would fix before shipping" follow-up
audited across all 251 pull requests (`#1`–`#252`, open and closed) against `main` (`8d88aa04`).
Every item keeps HyperRoute's standing gates: zero new KiCad DRC violations on all 29 benchmark
boards, strict `1t == Nt` determinism, and `>= 90%` C++ / `>= 80%` Python line coverage.

### 88. Release packaging, CI guardrails and deterministic fuzzing

**Status:** done 2026-12-17

**Result.** [PR #261](https://github.com/lfarrand/hyperroute/pull/261) packages the missing IPC
imports, checks short versions in context, records the router count and gap groups, corrects the
dashboard instructions and separates benchmark shards with `--shard-`. At `978c349f` the
[release dry run](https://github.com/lfarrand/hyperroute/actions/runs/49991068251) verified all
six archives and [CI fuzz](https://github.com/lfarrand/hyperroute/actions/runs/49991068125/job/154094591315)
passed. The single-thread fuzz harness stops at the first check after one million fine-search
expansions. Two 20,000-run trials with one binary produced identical corpora. Different instrumented
builds still produced different corpora. Item 20 needs fresh release gates at the tag commit.

**Review note (2026-12-16, `main` = `d59a3ce9`).** `tools/check_version.py` already refuses a version that sits inside a longer number (`spelled_out`): read each bullet against the code before starting.

**Why.** Six small release, CI and reproducibility gaps flagged across PRs `#13`, `#28`, `#32`,
`#33`, `#154`, `#156` and `#162`/`#167` were open at `d59a3ce9`:
1. Standalone IPC plugin release zips do not yet package `tools/connectivity_score.py` and
   `tools/connectivity_diff.py` alongside `kicad_roundtrip.py` and `session_copper.py`, so the
   route-preview diff shipped in `#162` would fail to import inside an installed release zip.
2. `fuzz/fuzz_dsn.cpp` still caps routing with wall-clock `time_limit_s`, so a fixed fuzz seed can
   explore different paths on faster vs slower runners (`#33`).
3. `tools/check_version.py --sources` matches the version string anywhere in a source file, which
   would false-positive on ordinary numbers once a short two-part version like `1.0` ships (`#13`).
4. `tools/bench_history.py` neither stores the router's own routed count (`router_routed`) so
   `FULL_BASELINES`'s `routed` can be checked directly against records (`#28`, `#32`), nor renders
   `gap_groups` / `gap_stripped_pours` in `docs/BENCHMARK_HISTORY.md` (`#154`).
5. `docs/DEVELOPMENT_DASHBOARD.md` still links to `docs/NEXT_50.html` and the old roadmap branch
   (`#156`), and `.github/workflows/benchmark.yml` shard parsing should use an unambiguous `--shard-`
   delimiter if a router label ever contains hyphens (`#167`).

**Do.**
- Add `tools/connectivity_score.py` and `tools/connectivity_diff.py` to `IPC_SHARED` in
  `tools/check_release_zip.py` and copy both into the IPC plugin zip in
  `.github/workflows/release.yml` (ship before tagging item **20**).
- Replace `time_limit_s` in `fuzz/fuzz_dsn.cpp` with a deterministic expansion budget so fixed-seed
  fuzzing is reproducible across machines.
- Tighten `tools/check_version.py --sources` with word/quote boundaries or context checks so short
  version strings (`1.0`) cannot match unrelated numeric literals.
- Record `router_routed` per board in `tools/bench_history.py` (with backward-compatible reading of
  older records), render `gap_groups` and `gap_stripped_pours` when present, and tighten
  `tests/python/test_tools.py` accordingly.
- Update stale `NEXT_50.html` references in `docs/DEVELOPMENT_DASHBOARD.md` to `docs/NEXT_STEPS.html`,
  and switch `.github/workflows/benchmark.yml` shard artifact names to an unambiguous `--shard-`
  delimiter.

**Tests.** Unit tests in `tests/python/test_tools.py` and `tests/python/test_checks.py` covering
`check_release_zip.py` (`IPC_SHARED` import verification), `check_version.py` with `"1.0"` against
numeric literals, `bench_history.py` `router_routed` + gap-group rendering, `test_briefs.py` /
`test_dev_dashboard.py`, a green CI `fuzz` run, and a green release dry run.

**Done when.** All six packaging, CI and deterministic-fuzzing gaps above are merged with unit tests
and a green release dry run confirming the IPC plugin zip imports `connectivity_score` and
`connectivity_diff` cleanly.

### 89. Harness and timing-protocol hardening

**Status:** done 2026-12-17

**2026-12-17.** [PR #270](https://github.com/lfarrand/hyperroute/pull/270) implements the five changes and checks the MC8 masks.
The [benchmark guide](BENCHMARKS.md#pc-timing-protocol) gives the commands and the limits of the checks.
The Python tests simulate power and clock failures on the shared PC.
The [local tests](../bench/sweeps/2026-12-17_item89-harness/README.md) covered 93.09% of the changed Python lines.
At `1defdb06`, [CI](https://github.com/lfarrand/hyperroute/actions/runs/50063031659/job/154338507253) reported 94% Python coverage for `tools` and `kicad_plugin`.
No file in `tools` imports `pcbnew` directly. The optional KiCad 10 adapter loads it at run time.

**Review note (2026-12-16, `main` = `d59a3ce9`).** Six places in five tools still import `pcbnew`: `tools/compare_routes.py`, `tools/connectivity_score.py`, `tools/kicad_roundtrip.py`, `tools/paired_bench.py` and `tools/rule_corpus.py` (twice). Item 136 lists which of them a run on KiCad 11 reaches.

**Added 2026-12-16 (PR `#258`):** Reconcile `tools/ab_bench.py --pin-main-cpu` strict main/worker affinity auditing with MC8's intentional two-CCD masks (`ScopeMainPin` switching main between `0x100000` and `0xffff` and workers to `0xffff`/`0xffff0000`).

**Why.** Five benchmark and evaluation tooling follow-ups were flagged in PRs `#151`, `#153`,
`#174`, `#212` and `#238`:
1. `tools/ab_bench.py` still relies on external wrapper scripts for Step M2 protocol enforcement
   rather than checking `--warmup`, `powercfg` / sleep-drift state, and `--large-pages`
   `first_refusal == null` directly (`#174`).
2. `tools/compare_routes.py` and `tools/connectivity_score.py` still import legacy SWIG `pcbnew`,
   leaving two tools outside `#212`'s SWIG-free `tools/kicad_noswig.py` path for KiCad 11 (`#212`).
3. `tools/paired_bench.py` tracks `verification_mode["refill"]` in its cache key while
   `kicad_roundtrip.run()` still derives refill from `keep_pours`, and Windows
   `CheckpointStore.preserve_incomplete_staging` lacks a retry wrapper around `shutil.move` (`#153`).
4. `tools/connectivity_score.py score-bench` writes ~2.9 MB JSON with full per-net pad groups and
   needs a `--compact-nets` option for lightweight sweeps (`#151`).
5. `tools/placement_eval.py`'s `export_kicad_pcb_to_dsn()` does not yet forward zone and keepout
   polygons for boards with copper pours or rule areas (`#238`).

**Do.**
- Add `--warmup`, pre/post `powercfg` / sleep-drift validation, and `--large-pages`
  `first_refusal == null` checks directly to `tools/ab_bench.py` (preserving existing CLI flags).
- Migrate `tools/compare_routes.py` and `tools/connectivity_score.py` onto `tools/kicad_noswig.py`
  so zero repo benchmark/scoring tools depend on SWIG `pcbnew`.
- Expose an explicit `refill` parameter on `kicad_roundtrip.run()`, pass it from
  `tools/paired_bench.py`, and add a bounded Windows retry wrapper for `shutil.move` in
  `CheckpointStore.preserve_incomplete_staging`.
- Add `--compact-nets` to `tools/connectivity_score.py score-bench`.
- Forward native zone and keepout polygons in `tools/placement_eval.py`'s
  `export_kicad_pcb_to_dsn()`.

**Tests.** Unit tests in `tests/python/test_tools.py`, `tests/python/test_no_swig_harness.py`, and
`tests/python/test_placement_eval.py` covering every new flag/branch, verifying zero `import pcbnew`
across `tools/`, and verifying a pour+keepout board round-trips cleanly through `placement_eval.py`.

**Done when.** All five harness follow-ups are merged with `>= 80%` Python coverage, zero `pcbnew`
imports left in `tools/`, and `tools/ab_bench.py` enforces the Step M2 timing protocol natively.

### 90. Native KiCad arc copper parsing and differential-pair geometry/EM fidelity

**Status:** done 2026-12-17

**Result (2026-12-17, PR #272).** The reader, length matcher, pair inspector, tuner and board
audit share the native arc geometry. The inspector measures the exact sweep between contacts.
`LeadAndFollow` requires one follower via for each lead transition. Both strategies can route a
fly-by pair with explicit endpoints and one pad pair per footprint.

The tuner corrected the 2.2832 mm mismatch on two consecutive tracks of a synthetic pair.
KiCad 10.0.9 found no violations or open connections on the original board or the tuned board.
The optional mask and via estimates met the analytical targets. The
[test results](../bench/sweeps/2026-12-17_item90-native-arcs/README.md) include the coverage measurements.
The [model description](ARCHITECTURE.md#native-copper-arcs-and-differential-pairs) gives the limits.

**Review note (2026-12-16, `main` = `d59a3ce9`).** `src/board_audit.cpp` already parses routed `(arc ...)` tracks into chords for the read-only audits: check each bullet against that before starting.

**Why.** Four differential-pair and native-I/O fidelity gaps were flagged in PRs `#150`, `#158`,
`#170`, `#173` and `#215`:
1. `KiCadPcb` does not yet parse and write back native KiCad `(arc ...)` copper tracks directly;
   only `src/length_match.cpp` handles arcs locally, leaving `diff_pair_inspector`,
   `diff_pair_tuner` and `board_audit` without shared arc-length and arc-obstacle support
   (`#150`, `#215`).
2. `LeadAndFollow` in `src/diff_pair_router.cpp` can place an unpaired via on one leg of a coupled
   pair (observed on `CSI_CLK_N`), and multi-pad fly-by differential topologies need explicit
   handling (`#158`).
3. `src/diff_pair_tuner.cpp` currently fits skew compensation into a single straight span instead
   of spilling compensation across multiple consecutive straight spans when one span is too short
   (`#173`).
4. `src/diff_pair_inspector.cpp` absorbs outer-layer solder-mask loading (`F.Mask`/`B.Mask`
   `epsilon_r` and thickness) into its uncertainty band rather than modeling conformal mask
   loading and 3D via parasitic delay analytically (`#170`).

**Do.**
- Teach `include/kr/kicad_pcb.hpp` and `src/kicad_pcb.cpp` to parse, represent, and round-trip
  native `(arc ...)` copper tracks without loss, and share that representation across
  `src/length_match.cpp`, `src/diff_pair_inspector.cpp`, `src/diff_pair_tuner.cpp` and
  `src/board_audit.cpp`.
- Enforce paired-via mirroring in `LeadAndFollow` and support multi-pad fly-by differential-pair
  topology extraction in `src/diff_pair_router.cpp`.
- Extend `src/diff_pair_tuner.cpp` to spill meander compensation across multiple consecutive
  straight spans deterministically when a single span is insufficient.
- Add optional conformal solder-mask loading and via-barrel parasitic delay modeling to
  `src/diff_pair_inspector.cpp`, documenting model equations and uncertainty bounds.

**Tests.** Catch2 tests in `tests/test_kicad_pcb.cpp`, `tests/test_diff_pair_router.cpp`,
`tests/test_diff_pair_tuner.cpp`, `tests/test_diff_pair_inspector.cpp` and
`tests/test_length_match.cpp` covering curved arc round-trip, `CSI_CLK` paired-via mirroring,
multi-span meander spillover, and conformal mask / via-delay accuracy against analytical targets,
plus live KiCad DRC on tuned outputs.

**Done when.** Native `(arc ...)` copper tracks round-trip cleanly across all four consumers,
`LeadAndFollow` enforces paired vias, multi-span tuning works with `0` KiCad DRC, and mask/via EM
models are verified with `>= 90%` changed-line coverage.

### 91. Remaining CLI flags and cross-module option plumbing

**Status:** done 2026-12-17

[PR #275](https://github.com/lfarrand/hyperroute/pull/275) adds ten CLI options.
The plane planner and the router use the same split plane limit.
Version 1 plans can set the decoupling distance for each net class.
The public router keeps protected wires and vias during a new route and session import.
The golden sessions and all eight regression sessions kept the same bytes.
Tests covered 403 of 411 changed lines with counters (98.05%).
The [user guide](USER_GUIDE.md#check-or-change-a-native-board) gives the commands.
The [test record](../bench/sweeps/2026-12-17_item91-cli/README.md) includes the KiCad 10.0.9 results and session hashes.

**Review note (2026-12-16, `main` = `d59a3ce9`).** The decoupling audit's options are `DecouplingAuditOptions` in `include/kr/teardrops.hpp`.

**Why.** Several standalone C++ library capabilities merged in Phases K–N and L still lack CLI
switches or cross-module option forwarding, as flagged across PRs `#161`, `#171`, `#173`, `#217`,
`#218`, `#220`, `#227`, `#241`, `#242` and `#248`:
1. Standalone CLI flags not yet exposed in `src/cli.cpp`: `--tune-diff-pair` (`#173`), `--via-span`
   (`#218`), `--protect-nets` (plus calling `normalize_existing_copper()` on `--pcb-in` and opt-in
   edge-pad outline windows, `#217`), `--pin-swap` (`#248`), `--yield-stop-exp` (`#171`),
   `--self-check` (`#161`), and `--infer-currents` / standalone `part_data` lookup CLI (`#241`,
   `#242`).
2. `AutoPlanesStageParams::allow_split_planes` is parsed in `src/routing_plan.cpp` (`#220`) but not
   yet forwarded into `RouterOptions` so `route_board()` honors `allow_split_planes = false`
   directly during live routing as well as pre-route planning.
3. `src/board_audit.cpp` / `src/routing_plan.cpp` lack optional per-netclass decoupling distance
   overrides (e.g., tighter limits for core/PLL rails vs bulk 5V rails, `#227`).

**Do.**
- Wire the missing opt-in CLI options above into `src/cli.cpp` and document every option in
  `src/cli.cpp` usage text, `README.md`, and `docs/USER_GUIDE.md` so `tools/check_options.py`
  passes.
- Propagate `allow_split_planes` from `AutoPlanesStageParams` into `RouterOptions` and respect it
  during `route_board()`.
- Add per-netclass decoupling distance overrides to the declarative routing plan (`schema_version`
  compatible) and decoupling PI audit.
- Ensure default behavior when none of the new flags is passed stays 100% bit-identical (`[golden]`
  and baseline `.ses` SHA-256 unchanged).

**Tests.** Catch2 CLI and integration tests for each flag (including invalid arguments, atomic
output / alias guards, `allow_split_planes = false`, per-netclass decoupling overrides, and
`--self-check`), `tools/check_options.py`, and live KiCad DRC checks where outputs are written.

**Done when.** All listed CLI switches and cross-module option forwards are merged, documented,
pass `tools/check_options.py`, keep default routing bit-identical, and reach `>= 90%` changed-line
coverage.

### 92. KiCad IPC plugin live-editor orchestration, native zone commit and non-blocking export

**Status:** open

**PR review (2026-12-17).** Include #162’s dense-board live check of pane sizes, high-DPI scaling, pan and zoom. Exercise item 58’s pair inspector and item 60’s tuner from the editor (#170, #173). Show the selected pair and tuning preview before Apply, then verify Discard and a single Undo.

**Review note (2026-12-16, `main` = `d59a3ce9`).** `LiveBoard` is in `kicad_plugin/hyperroute_ipc/hr_kicad.py`, and `plugin_tabs.py` already builds the `--place`, `--bus-corridors` and `--guide-layer` arguments.

**Why.** Four KiCad IPC plugin UX and integration follow-ups remain open from PRs `#34`, `#162`,
`#172`, `#221` and `#251`:
1. `kicad_plugin/hyperroute_ipc/hr_core.py` and `hr_ui.py` still need interactive wx editors wired
   directly to the `--autoroute` / `--plan` C++ orchestrator, plus `LiveBoard.plan()` native zone
   commit support so the native-zone Apply guard can be lifted with a live single-undo zone test
   (`#221`).
2. `PluginTabSettings` in `kicad_plugin/hyperroute_ipc/plugin_tabs.py` intentionally froze at
   `schema_version = 1` in `#251`; new tab controls for `--place`, `--bus-corridors` and
   `--guide-layer` must evolve in lockstep with `src/routing_plan.cpp` (`#251`).
3. DSN export in `hr_core.py` still runs on the wx main thread, freezing repainting and Cancel
   responsiveness on large boards (`#34`).
4. Live `focus_finding` / `select_pad_by_uuid` selection + viewport pan/zoom (once `kicad-python`
   exposes camera/zoom RPC) and multi-candidate route-preview comparison remain open (`#162`,
   `#172`).

**Do.**
- Wire `hr_core.py` and interactive wx editors in `hr_ui.py` to invoke `--autoroute` / `--plan`,
  implement `LiveBoard.plan()` native zone commit, and lift the native-zone Apply guard once
  verified under a single KiCad undo step.
- Extend `PluginTabSettings` and `src/routing_plan.cpp` in lockstep (preserving backward
  compatibility for `schema_version = 1` plans) to expose `--place`, `--bus-corridors` and
  `--guide-layer` settings.
- Move DSN export off the wx main thread onto a worker thread so the progress dialog repaints and
  Cancel responds immediately on large boards.
- Add `focus_finding` / `select_pad_by_uuid` selection (with viewport pan/zoom when supported by
  `kicad-python`) and multi-candidate preview comparison.

**Tests.** Headless unit tests in `tests/python/test_plugin_tabs.py` and
`tests/python/test_ipc_plugin.py` covering worker-thread export cancellation, `LiveBoard` zone
commit + undo batching, schema compatibility between `plugin_tabs.py` and `src/routing_plan.cpp`,
and `focus_finding` dispatch, plus live KiCad IPC verification on Lee's PC.

**Done when.** Interactive wx tabs drive `--autoroute`/`--plan` end to end, native zone commits
apply in a single undo, DSN export never blocks the wx UI thread, and Python coverage stays
`>= 80%`.

### 93. Power-plane and closed-loop copper escalation hardening

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `tests/test_existing.cpp` does not exist; the file is `tests/test_existing_normalize.cpp`.

**Why.** Five power-plane, current-sizing and closed-loop escalation follow-ups were flagged in
PRs `#17`, `#208`, `#210`, `#225`, `#240` and `#250`:
1. Multi-component / concave split planes, castellated edge pins, and routing-time awareness of
   split-plane bridge channels remain follow-ups for `pico-ice` (`298 -> 311`) and the remaining
   `1` tightly boxed thermal island (`139/140`) on `ESP32-C3-DevKit-Lipo` (`#210`, `#240`).
2. Outer-layer starved-thermal pads currently fall back straight to solid connect; a local
   clearance relaxation pass before solid-connect fallback and per-branch / per-layer width
   stepping remain open (`#225`).
3. In `src/place_route_loop.cpp`, high-current inter-layer transitions that fail via-barrel
   ampacity (`via_count < required_via_count`) only flag and widen tracks; automatic parallel
   via-stitching escalation (or plane promotion) would let the loop self-correct single-via
   bottlenecks (`#250`).
4. `src/current_sizing.cpp` does not yet apply optional IPC-2152 adjacent-plane thermal-coupling
   modifiers using distance to nearest continuous reference plane from
   `KiCadStackup::dielectrics_between` (`#208`).
5. Incremental `--drop-dangling` lacks a regression test (and edge-case check) for a trace that
   crosses a copper pour without having an endpoint or via inside the pour (`#17`).

**Do.**
- Improve split-plane polygon splitting and bridge-channel awareness in `src/power_planes.cpp` for
  concave cutouts, castellated edge pins, and boxed thermal islands (`pico-ice`,
  `ESP32-C3-DevKit-Lipo`).
- Add bounded outer-layer starved-thermal local clearance relaxation before solid-connect fallback
  and per-branch / per-layer width stepping in `src/power_planes.cpp` / `src/current_sizing.cpp`.
- Add automatic parallel via-stitching escalation (with DRC verification) for single-via ampacity
  bottlenecks in `src/place_route_loop.cpp`.
- Add optional IPC-2152 adjacent-plane thermal-coupling modifiers in `src/current_sizing.cpp` using
  `KiCadStackup::dielectrics_between`.
- Audit and add a regression test in `tests/test_existing.cpp` for `--drop-dangling` crossing a
  copper pour without endpoints inside it.

**Tests.** Catch2 tests in `tests/test_power_planes.cpp`, `tests/test_place_route_loop.cpp`,
`tests/test_current_sizing.cpp` and `tests/test_existing.cpp`, plus live KiCad DRC verification on
`pico-ice` and `ESP32-C3-DevKit-Lipo` (`0` new DRC, `1t == Nt` deterministic).

**Done when.** All five power-plane / escalation follow-ups merge with `0` new KiCad DRC,
`1t == Nt` determinism, `>= 90%` changed-line coverage, and verified improvement on boxed islands
and single-via ampacity test cases.

### 94. Post-smoothing clear-path recovery, regional GND co-negotiation, KiCad 10.0.9 escape parity and negotiable escape lanes

**Status:** in progress

**19 December 2026, [repeat after item 82](../bench/sweeps/2026-12-19_item94-escape-lanes/README.md).**
All 29 default sessions matched item 82. KiCad 10.0.9 counted 6,745 of 7,523
connections in `pc/0034` and `krt-boards/0027`. With `--escape-lanes`, the same
boards gained 151 connections and lost 176 by net, for a total of 6,720.
Neither run added a DRC violation. The PC was in use.

**Work left on 19 December 2026 after [PR #278](https://github.com/lfarrand/hyperroute/pull/278).**
Keep `--escape-lanes` off by default. The separate escape planner already connects
534 of 534 on `coldfire` with KiCad 10.0.9. The lane option connected 533 of 534 on C10 and again after item 82.

1. Check losses by net with fixed and negotiable lanes. Start with OrangeCrab and Glasgow.
   With lanes, OrangeCrab connected 540 of 735 against 548 by default. Glasgow
   connected 732 of 811 against 745. Only OrangeCrab used negotiable guides.
   Isolate the effect of fixed lanes on Glasgow. OrangeCrab has only through vias.
   The blind via and microvia results below are from synthetic boards.
2. Test recovery of clear paths after smoothing. Separate its effect from the recovery
   after via removal in item 41. Test bounded `B.Cu` GND co-negotiation on `StickHub`
   and `interf_u` separately from the joint repair in item 82.
3. Review the limit on whole-net rip-up on OrangeCrab before changing pruning.
   Decide whether to remove `--via-renegotiate` and whether to enable `--pass-rollback`
   by default. Keep the current defaults until the tests support a change.
4. Qualify each candidate on all 29 boards in an exclusive M2 session. Compare completion
   and expansions, check for zero new DRC violations and compare one thread with multiple
   threads. Record both suites and the decision for each candidate.

**Escape checks (2026-12-17, [evidence](../bench/sweeps/2026-12-17_item94-escape-lanes/README.md)).**
Against the 16 December ledger, the optional guides raised OrangeCrab from 494 to 540 of 735 connections.
The default gave 547. Only OrangeCrab used guides.
With `--escape-lanes`, KiCad 10.0.9 counted 6,712 of 7,523 connections. The default ledger gave 6,735.

After C10, the repeat at `d4949d78` gave 6,719 of 7,523 connections on 29 boards with zero new violations.
The C10 default gave 6,743. By net, the lane option gained 151 connections and lost 175.
OrangeCrab kept 540 against 548. Glasgow kept 731 against 743. Keep the option off by default.

The synthetic blind via and microvia cases each reached 16 of 16.
The separate prune check traced the OrangeCrab loss to the limit on whole-net rip-up.

The PC was in use. The 19 December repeat above supplies the benchmark records.
Exclusive qualification remains open.
Item 41 covers recovery after via removal. Item 82 covers repair.
This check does not qualify a change to GND negotiation or to the C12 options.

**Review note (2026-12-16, `main` = `d59a3ce9`).** **Partly met.** `coldfire 534/534` on KiCad `10.0.9` holds since `#255` (`664f6df4`; `pc/0024` to `pc/0026`), so that bullet is done. The commit `eb6850dd` cited here is not an ancestor of `main`. On `pc/0026` `StickHub` is at `222/226` and `interf_u` at `198/200`. The other bullets are open.

**Update (2026-12-16, PRs `#255` & `#258`):** Sub-item 1 (`coldfire` KiCad `10.0.9` `534/534`) is already resolved by PR `#255` (`eb6850dd`, 1 nm RoundRect QFP fix). Added from PR `#258` Step `C12` qualification: drop `--via-renegotiate` (`0/41` commits, `+3.08%` wasted exp), audit `orangecrab_ext_pll -8` under `--prune-unroutable`, and evaluate promoting `--pass-rollback`'s best-snapshot dual-settlement (`+7` on `haasoscope_pro_max_test`, `0/29` regressions, `+0.14%` exp).

**Why.** Four concrete completion and escape follow-ups were documented in PRs `#164`, `#223`,
`#239` and `#252`:
1. Under KiCad `10.0.9` (which changed RoundRect corner export radii from `250.951` to
   `250.000 um`), `kit-dev-coldfire-xilinx_5213 --escape-planner` moved from `534/534` to `532/534`
   (`#252`); restoring `534/534` under KiCad `10.0.9` keeps `coldfire` complete.
2. `via pair removal`, `layer-change reroute` and `pull_tight` open new clear channels *after*
   `cleanup second chance` finishes (e.g. `video` `/DQ10` `U4-4`, `interf_u` `BUS1-59`, `fb_t2q_*`);
   a bounded post-smoothing clear-path recovery pass was deferred from item 39 (`#164`).
3. On `StickHub` (`224/226`) and `interf_u` (`197/200`), witnessed/regional repair gets
   `+1V8`/`+3.3V` down to 5–6 conflicting cells around `GND` on `B.Cu`; targeted `GND`
   co-negotiation with a bounded via-clearing budget is the next candidate toward `226/226` and
   `200/200` (`#239`).
4. On ultra-fine-pitch 0.4–0.5 mm BGAs (`orangecrab_ext_pll`), static `--escape-lanes` freeze
   channels ahead of negotiation; pairing `--escape-lanes` with blind/micro-vias and negotiable
   escape corridors is needed before considering default-on promotion (`#223`).

**Do.**
- Diagnose the two KiCad `10.0.9` RoundRect opens on `coldfire --escape-planner` and restore
  `534/534` cleanly with `0` new DRC.
- Prototype and measure a bounded post-smoothing clear-path recovery pass in
  `src/router_cleanup.cpp` (only firing on remaining open connections after `pull_tight`).
- Prototype targeted `B.Cu` `GND` co-negotiation with a bounded via-clearing budget in
  `src/router_repair.cpp` for `StickHub` and `interf_u`.
- Extend `--escape-lanes` in `src/router_escape.cpp` to combine partial-span/micro-vias with
  negotiable escape corridors on `<= 0.5 mm` pitch BGAs.
- Qualify each sub-change across all 29 benchmark boards on Lee's PC under the Step M2 timing
  protocol, keeping only sub-changes that improve completion with `0` new DRC and acceptable
  expansion cost.

**Tests.** Unit tests in `tests/test_router.cpp` and `tests/test_escape_lanes.cpp`, full 29-board
KiCad DRC check (`0` new violations), `1t == Nt` determinism, and exclusive PC records (`pc/` +
`krt-boards/`) for kept output-changing sub-changes.

**Done when.** `coldfire --escape-planner` reaches `534/534` on KiCad `10.0.9`, and each of the
three remaining recovery/escape candidates is measured on all 29 boards on Lee's PC and either
merged with `0` new DRC + updated baselines or recorded as not kept with its evidence.

### 95. Large-board compute and memory scaling follow-ups

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** Both `settle_conflicts_parallel` and `second_chance_parallel` are in `src/router_endgame.cpp`. Item 148 adds the measured peak memory this item's worker counts need.

**Why.** Four multicore and large-board memory/code-structure follow-ups were flagged in PRs `#195`,
`#211`, `#232` and `#245`:
1. Under `--wide-batch` on `video-4x` / `video-16x`, per-worker `B=4` `CoarseHeuristic` tables
   (`~123–141 MiB/worker`) cap worker count at `9` (`4×`) and `7` (`16×`) inside the `2 GiB`
   budget (`#232`); tile-paging or sharing read-only coarse heuristic layers across workers would
   unlock `16` workers within `2 GiB`.
2. In `--portfolio N` (`src/router_portfolio.cpp`), cores freed by early-finishing attempts sit
   idle instead of deterministically helping remaining straggler attempts (`#195`).
3. If Step MC7 profiling shows `CoarseHeuristic (B=4)` still dominates solo-search time, evaluate
   optional `Q=8` parallel sharding for its construction (`#211`).
4. Deduplicate shared `RepairOverlay` setup/guard/stats-replay code between
   `settle_conflicts_parallel` and `second_chance_parallel`, and evaluate optional reverse-clearance
   forbid retries in `second_chance_parallel` if 29-board / `16×` qualification reveals any
   multi-class completion gap (`#245`).

**Do.**
- Tile-page or share read-only `CoarseHeuristic` tables across workers in `src/heuristic.hpp` /
  `src/router_grid.cpp` so `--wide-batch` reaches `16` workers inside `2 GiB` on `video-4x` and
  `video-16x` with bit-identical output.
- Add deterministic dynamic thread redistribution across remaining attempts in
  `src/router_portfolio.cpp` without altering any attempt's route or winner selection.
- Refactor shared `RepairOverlay` helpers in `src/router_endgame.cpp` / `src/router_repair.cpp` and
  screen reverse-clearance forbid retries plus optional `Q=8` `CoarseHeuristic` sharding on Lee's
  PC under the Step M2 protocol.

**Tests.** Unit tests for shared/paged `CoarseHeuristic` bit-identity, `--portfolio` determinism
(`1t == 8t == 16t` identical `.ses` SHA-256), `RepairOverlay` refactor parity, and exclusive-PC
interleaved Step M2 A/B benchmarks on `video`, `coldfire`, and `video-4x`/`16x`.

**Done when.** Shared/paged `CoarseHeuristic` unlocks `16` workers within `2 GiB` on `video-4x` /
`video-16x` with bit-identical routes, `RepairOverlay` duplication is removed, and portfolio/MC7
follow-ups are measured on Lee's PC with `0` new DRC and `1t == Nt` determinism.

### 96. Thermal/DC solver and analytical placer scaling for large and complex boards

**Status:** in progress

**Partial result (2026-12-17, [PR #276](https://github.com/lfarrand/hyperroute/pull/276)).**
The [Windows checks](../bench/sweeps/2026-12-17_item96-thermal-placement/README.md)
cover both 45° slopes, 252003 thermal cells, 251001 DC cells and placement up to 2000 parts.
The optional multigrid solver kept the requested pitch on both grids.
The new spatial index preserved the small fixture and the order of the exact checks.
The optional empirical model reduced probe errors on two synthetic boards.
Its largest error was 25.58 °C. Use a full solve to check temperature limits.

**Open.** Item 175 must supply independent motor channel labels before calibration.
Keep the verification set separate. The `splitflap_driver` check verifies repeatability only.
No threshold changed. Separate phase profiles and speed checks need an exclusive PC.
Local mesh refinement, the aggregation comparison and platform qualification remain open.

**Added 2026-12-16 (FYTA trawl, [FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), rows 3 and 11).** Two more ways to the same goal, both FYTA's statements and to be measured here: refine near the heat sources only, where FYTA's mesh study moved the rise by 0.4–1.8% against 0.03–0.07% elsewhere, in place of coarsening the whole board; and weigh an aggregation multigrid against the geometric one, which FYTA says copes with conductivities a thousand to one apart, as copper and laminate are.

**2026-12-17.** Profile assembly, solve and reporting separately. Compare serial and threaded work on small grids. Report true residuals, heat balance, peak and local probe changes, iteration limits and cancellation. Reject unconverged or non-finite results for qualification. Preserve the current CPU path and apply the PC timing protocol to any speed claim.

**Why.** Four scaling and accuracy refinements for `>= 500`-part and `> 250k`-cell boards were
deferred from Phase L's initial PRs (`#234`, `#236`, `#237`, `#244`):
1. `src/thermal_dc.cpp` uses a 4-connected Manhattan min-cut (up to `sqrt(2)` staircase bound on
   45° tracks) and single-grid iterative solve (`auto_coarsen` required above `250k` cells/layer);
   45° diagonal-angle projection and geometric multigrid preconditioning remove both limits (`#234`).
2. `src/placer.cpp` uses `O(N^2)` pairwise density spreading and legalizer collision checks, which
   needs a spatial grid index to stay fast on `>= 500`-part boards (`#237`).
3. `src/region_infer.cpp` needs refined mixed-vs-power thresholds against a hand-labelled corpus so
   homogeneous multi-channel motor-driver boards (`splitflap_driver`) separate driver sub-blocks
   cleanly from logic blocks (`#236`).
4. `src/thermal_placement.cpp` uses rectangular Neumann mirror images; boards with complex
   non-rectangular cutouts or asymmetric heat sinks benefit from a coarse multi-point empirical
   Green's-function correction (`#244`).

**Do.**
- Add optional 45° diagonal-angle min-cut projection and geometric multigrid preconditioning for
  large grids (`> 250k` cells/layer) in `src/thermal_dc.cpp`.
- Replace `O(N^2)` density-spreading and legalizer overlap loops in `src/placer.cpp` with a
  deterministic spatial grid index, preserving bit-identical output on small boards where practical
  and verifying scaling on synthetic 500–2,000-part boards.
- Tune mixed-vs-power classification thresholds in `src/region_infer.cpp` against hand-labelled
  multi-channel motor-driver boards (`splitflap_driver`).
- Add a coarse multi-point empirical Green's-function correction for non-rectangular cutouts and
  asymmetric heat sinks in `src/thermal_placement.cpp`.

**Tests.** Catch2 tests in `tests/test_thermal_dc.cpp` (45° diagonal trace resistance/min-cut and
large-grid multigrid convergence), `tests/test_placer.cpp` (`500`-part deterministic legality &
speed), `tests/test_region_infer.cpp` (motor-driver separation), and
`tests/test_thermal_placement.cpp` (L-shaped cutout / asymmetric heatsink error reduction vs full
thermal solve).

**Done when.** All four Phase L scaling/accuracy refinements pass unit tests across Windows/Linux/
macOS with deterministic output and `>= 90%` changed-line coverage.

### 97. Geometry and core test-hygiene cleanups

**Status:** done 2026-12-18

**Result (2026-12-18, [PR #279](https://github.com/lfarrand/hyperroute/pull/279)).**
The plan check accepts a chain in one wave. It reports the IDs in a cycle and excludes
items that only depend on the cycle. The 93-step queue keeps its separate check.

The process test uses a socket signal before the timeout. The Windows test uses a
controlled clock with real sockets. It checks for no response at 159 ms and HTTP 408
at 160 ms. Both socket tests passed 50 consecutive runs on Windows.

The segment test checks all eight orders for 200,000 pairs. The old code gave two
answers at index 77,711. The distance test now covers coordinates up to `1e308`.
At that offset, the old scale factor reduced the squared length of a short segment to zero.
For a horizontal or vertical segment at large coordinates, the function now finds the nearest point directly.

The distance and clearance checks now use the same limit for large coordinates.
The limit is `kZeroGap / (16 × double epsilon)`, approximately 281 m.
The factor of 16 allows for roundoff in the projection.
At or above this limit, the router checks each endpoint of a diagonal first.
For an interior projection, it divides twice the triangle area by the segment length.
The calculation keeps the low bits of each product and sum.

The old projection gave 4.24264 µm for (3, 3) on the line from (−1e308, −1e308)
to (1e308, 1e308). The correct distance is zero.
The old clearance check missed a circle on the diagonal at `1e140`.
The tests now cover contact, a positive gap and the exact clearance limit in both directions.
All 224 reference cases around the old threshold passed with GCC and MSVC.
All 10,000 synthetic cases at ordinary board coordinates kept the same results as `main` at `5e76d9db`.

The orientation test also reported contact between two parallel segments at `1e308`.
Their separation was `1e308 / sqrt(8)`. Even the first subtraction can overflow for opposite signs.
If a coordinate has magnitude at least 2^500, the test scales all three points by one power of two
before subtraction. The original formula still applies at KiCad coordinates.
The tests check the gap, the intersection and the floating-point exception flags in all eight orders.

Just below the new limit, two of 56 synthetic cases exceeded the reference tolerance of `1e-12`.
The maximum error was `8.43e-8` µm. Both errors were below `kZeroGap` (`1e-6` µm).

The exact boundary rule and the cancel poll test on `main` needed no change.
The [free disk proof](ARCHITECTURE.md#router) gives a sufficient radius above 5m/4.
The old limit near m fails at the midpoint of a diagonal.

The [final comparison](../bench/sweeps/2026-12-18_item97-geometry/README.md) at `f722457f`
matched all 29 session hashes, expansion counts and via counts from item 172.
KiCad 10.0.9 counted 2,805 of 2,835 demo connections and 3,940 of 4,688 KRT connections,
with no new DRC violations. The two PC records are `pc/0029` and `krt-boards/0022`.
ColdFire with the planner connected 534 of 534. Both incremental checks restored all open
connections. All 228 changed executable C++ lines and all 44 Python lines were covered.

**PR review (2026-12-17).** Check the numbered plan for cycles within a wave (#38). A chain inside one wave is valid. Reject a two-item cycle and a longer one with the offending IDs. Keep the existing separate check of the 93-step queue.

**Review note (2026-12-16, `main` = `d59a3ce9`).** **Partly met.** Two bullets hold on `main`: `point_in_shape`'s boundary policy is written at its definition in `src/geometry.cpp`, and the 150 ms sleep is gone from `tests/test_router.cpp` (`cancel_poll_ms = 0`). Open: `segments_intersect` symmetry, the `dist_point_segment` overflow guard, `free_skip_`, the `time.sleep(4)` calls in `tests/python/test_tools.py`, and the slow-client flake in `tests/test_live_view.cpp`. Item 143's generator checks the first two.

**Added 2026-12-16 (PRs `#255`, `#258`):** Fix intermittent Windows CI wall-clock flake in the `live_view` Slowloris deadline test observed on `#255` and `#258`.

**Added 2026-12-16 (Sculta trawl, [SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md)).** A method for the `segments_intersect` bullet: Sculta gets results that do not depend on the order of the operands by always computing from the lexicographically smaller one. Sorting each segment's endpoints, and then the two segments, before `orient` runs makes all eight argument orders agree by construction; the test is that they do. It may move routes, so this item's 29-board check applies.

**Why.** Five small correctness, proof and test-hygiene loose ends flagged in PRs `#22`, `#42`,
`#52`, `#57`, `#59` and `#66` remain open on `main`:
1. `segments_intersect` can return a different answer when segment endpoints are swapped at the edge
   of `orient`'s tolerance (1 in 200,000 pairs, `#59`), and `point_in_shape` boundary membership
   tolerance remains undecided (`#52`).
2. `dist_point_segment` dot products can still overflow for extreme coordinates near `1e155` (`#42`).
3. The padded free-disk skip (`free_skip_` in `src/router_grid.cpp` / `src/router_internal.hpp`)
   lacks a mathematical proof or disable switch and showed no measurable time gain (`#66`).
4. Two deterministic tests still rely on wall-clock sleeps: a `150 ms` wait for `cancelled()`'s
   `100 ms` poll window in `tests/test_router.cpp` (`#22`) and a `4 s` sleep in
   `test_timeout_kills_grandchildren` in `tests/python/test_tools.py` (`#57`).

**Do.**
- Decide and implement (or explicitly document in `include/kr/geometry.hpp` if route stability
  forbids changing it) symmetric endpoint-order handling in `segments_intersect` and boundary
  tolerance policy in `point_in_shape` (if routes move, measure on all 29 boards with `0` new DRC).
- Scale coordinates or guard dot products in `dist_point_segment` (`src/geometry.cpp`) so extreme
  coordinates near `1e155` cannot overflow to `inf`/`NaN`.
- Either write a complete geometric proof for `free_skip_` in `src/router_grid.cpp`, gate it behind
  a debug switch, or remove it if an exclusive Step M2 PC A/B confirms zero slowdown and bit-exact
  output.
- Replace the `150 ms` wall sleep in `tests/test_router.cpp` with a deterministic cancel-poll clock
  or reset hook, and replace the `4 s` fixed sleep in `test_timeout_kills_grandchildren`
  (`tests/python/test_tools.py`) with bounded polling/synchronization.

**Tests.** Catch2 tests in `tests/test_geometry.cpp` (endpoint-swap symmetry, `1e155` overflow
guard, boundary cases) and `tests/test_router.cpp` (sleep-free cancel-poll test), Python test in
`tests/python/test_tools.py`, and `[golden]` / 29-board regression checks if any routing path is
touched.

**Done when.** All five geometry and test-hygiene items are resolved cleanly with zero wall-clock
sleeps left in those tests, `>= 90%` C++ / `>= 80%` Python coverage on changed lines, and `0` new
KiCad DRC.

### Phase S: added on 2026-12-16: Copperhead feature-parity candidates (items 98 to 115)

Eighteen items (**98 to 115**) from the 2026-12-16 trawl of Copperhead (`main` `f6a29b36` /
`v0.15.1`, unmerged branch `pcb-placement` `313cc2a6`, unmerged branch `issue-141-layout-quality`,
`copperheadhq/copperbench`, `copperheadhq/PCBGolf`, `https://copperhead.sh/`, and
`https://docs.copperhead.sh/`). Every candidate is verified not to duplicate features already built
on `main` (`e11bff3e`) or already planned in items `1`–`97`. All standing gates of
[AGENTS.md](../AGENTS.md) hold on every item: `0` new KiCad DRC violations across all 29 boards,
`1t == Nt` determinism, `>= 90%` C++ / `>= 80%` Python changed-line coverage, and `check_options.py`
parity for every new CLI switch.

### 98. Automatic track cost on poured inner layers

**Status:** in progress

**2026-12-17.** [PR #280](https://github.com/lfarrand/hyperroute/pull/280) adds `--pour-layer-cost` and a comparison of new track lengths.
The [checks](../bench/sweeps/2026-12-17_item98-pour-layer-cost/README.md) separate the normal benchmark from the cases with pours.
After C10, all 29 default and optional sessions match the reference at `2b7a1377` byte for byte.
KiCad confirmed 6,743 of 7,523 connections. No board lost a connection or had a new DRC violation.
The standard harness removes the pours.

With pours, the inner share fell from 42.36% to 6.29% on coldfire.
On video, it fell from 48.76% to 10.90%.
KiCad confirmed 16 more connections on coldfire and 123 more on video. Both boards used more vias.

On video the option closed 11 signal connections. C10 had already closed `/TVG7` in the control run.
The option left one new open connection on `/X_IRQ` at pad 11 of U24.

**2026-12-18.** The [repeat on main at `a0cdbaf7`](../bench/sweeps/2026-12-18_item98-pour-layer-cost/README.md)
matched all 29 item 99 sessions with the option off and on. The standard runs strip pours.
KiCad confirmed 6,745 of 7,523 connections and zero new DRC violations in `pc/0031`
and `krt-boards/0024`. The four sessions with pours matched the 17 December checks.
Keep the option off by default. Find how to keep `/X_IRQ` connected and explain why
KiCad reports more open power connections than the router with the option on.
The difference is nine on coldfire and 13 on video.

**2026-12-19.** The [KiCad replay](../bench/sweeps/2026-12-19_item98-refill/README.md)
accounts for the power counts. With the option on, separate groups of filled copper
explain nine extra opens on ColdFire and 12 on video. U9-4 has no contact with the GND zone.
On video, a 32.8 µm interval for the track centre falls between grid columns.
A local change to the saved session connected U24-11 without a new DRC error.
The router still misses this path. Test a local adjustment and check all 29 boards
before accepting a routing change. Keep the default settings.

**Why.** Copperhead measures the pour cover of each inner layer (`src/routing-engine/specctra-helper.py`: `poured_inner_layers`, `add_layer_costs` at `f6a29b36`; `docs/src/content/docs/reference/routing-survey.md`). A layer with `>= 80%` pour cover gets a track cost of `3`, cutting HackRF One's inner-layer route share from `64%` to `1%`. HyperRoute applies plane discipline only to planes created by `--auto-planes` or `--plane`; `--layer-cost` is manual and `--obstacle-zones` is a hard block.

**Do.**
- Add an opt-in option that derives per-layer track cost from existing copper pours on inner layers and records each layer and its pour cover in `--report`.
- Let any manual `--layer-cost` value override the derived cost.
- Keep output 100% byte-identical when the option is off.

**Tests.** Unit tests for pour-cover calculation, `>= 80%` threshold behavior, manual override precedence, and `--report` JSON fields; 29-board regression confirming `0` lost connections and `0` new KiCad DRC violations.

**Done when.** The opt-in option derives inner-layer cost from existing pours, manual `--layer-cost` overrides it, `--report` records each layer's pour cover and before/after inner-layer route share, 29/29 boards lose `0` connections with `0` new DRC, and default output stays byte-identical.

### 99. Clearance-margin metrics and spacious-first routing stage

**Status:** done 2026-12-17

**2026-12-17, [PR #281](https://github.com/lfarrand/hyperroute/pull/281).** The route stage accepts
`clearance_scale` and rejects unknown keys. Without the key, it uses the original rules.
The report and the benchmark records include `clearance_min_ratio` and `tight_segment_share`.
Both are null when no segment has a positive rule against foreign copper.

The [comparison](../bench/sweeps/2026-12-17_item99-clearance/README.md) matched all 29 default sessions at `5e76d9db`.
After the merge of #274, all 29 sessions matched the new reference at `2b7a1377`.
KiCad 10.0.9 counted 6,743 of 7,523 connections. No board lost a connection or had a new DRC violation.
Both regression gates and all eight determinism checks passed.

The [final comparison](../bench/sweeps/2026-12-18_item99-clearance/README.md) on 18 December
matched the 29 item 97 sessions. KiCad counted 6,745 of 7,523 connections with zero new
DRC violations. The two clearance fields in `pc/0030` and `krt-boards/0023` match the
route reports on all 29 boards. Both are null on the board without tracks.

**Why.** Before item 99, HyperRoute had a single fixed `--clearance-margin-um` and no clearance ratios in `--report`.

Copperhead uses 1.5 times the clearance rule up to 0.5 mm before the last stage.
It uses the original rule in the last stage. It reports the minimum ratio and the share of segments within 10% of the rule.
See `pcb-placement` at `313cc2a6`, `docs/src/content/docs/concepts/routing.md` and `clearanceMargin` in `src/pcb/verify/metrics.ts`.

**Do.**
- Add `clearance_min_ratio` and `tight_segment_share` to `--report` (and `tools/bench.py` records).
- Extend item 72's declarative routing plan (`src/routing_plan.cpp`) so a stage accepts an optional clearance scale (while continuing to reject unknown keys).
- Keep output 100% byte-identical when the stage key is absent.

**Tests.** Catch2 unit tests for `clearance_min_ratio`, `tight_segment_share`, stage-scale parsing and unknown-key rejection; 29-board A/B confirming `0` lost connections and `0` new KiCad DRC violations.

**Done when.** `--report` emits both metrics for every board, routing-plan stages accept a clearance scale while rejecting unknown keys, a 29-board A/B shows `0` lost connections and `0` new DRC, and output stays byte-identical when the key is absent.

### 100. Net assertions from datasheet bounds

**Status:** done 2026-12-17

**Result.** `--net-bounds` checks the final native copper. Both reports give the measured value and limit for each check.
On the synthetic power stage, the direct SW route passed all three limits.
The detour failed all three. Both routes passed the original board audit.
With and without the limits, the CLI wrote identical sessions and identical native boards in separate directories.
See the [measurement rules](USER_GUIDE.md#check-limits-for-a-net), [tests](../tests/test_net_bounds.cpp)
and [results](../bench/sweeps/2026-12-17_item100-net-bounds/README.md).

**Why.** `copperbench` (`tasks/do-tps5430-route-power-stage/README.md`, `scripts/lib/layout.ts`) converts datasheet layout guidance into measured per-net bounds: maximum routed copper area excluding pad copper, maximum conductor length against a pad-gap spanning tree, and minimum track width along the widest copper path. Before item 100, the board audit had no file for these limits.

**Do.**
- Define a strict JSON per-net bounds schema (maximum routed copper area excluding pads, maximum length, and minimum widest-path width) and load it in a read-only post-route check (`src/board_audit.cpp`, `src/audit_report.cpp`, `src/cli.cpp`).
- Emit measured vs permitted values for every bound in `--audit-json` and `--report-html`.

**Tests.** Catch2 tests covering valid/invalid schemas, pad-copper exclusion, widest-path width, and synthetic good vs bad TPS5430-style power-stage fixtures; byte-identity test proving routed copper never changes with or without the bounds file.

**Done when.** The strict JSON bounds file checks area, length and minimum path width per named net, `--audit-json` reports measured and permitted values, a reference route passes while bad routes fail each bound, and routed copper stays byte-identical.

### 101. Layout reuse from a reference board

**Status:** done 2026-12-17

**Result.** [PR #283](https://github.com/lfarrand/hyperroute/pull/283) adds
[`--reuse-layout`](USER_GUIDE.md#use-a-layout-from-an-earlier-revision).
The separate `placement_reuse` module uses the public placer functions.
The solver and the evaluation inputs for items 46 and 61 stay independent of the reference.
The synthetic revisions keep the relative poses of R5 and C1 after a 90 degree turn.
TP1 fits on the new board. The oversized TP1 case gives its reference and no output board.
All three variants give identical boards and deltas with one and four threads.
The staged poses, board and item 46 report match main at `2b7a1377` byte for byte on the corrected target.
See the [evidence](../bench/sweeps/2026-12-17_item101-layout-reuse/README.md).

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `docs/src/content/docs/concepts/placement.md`, `src/pcb/engines/reuse/{match.ts,transfer.ts,delta.ts,variants.ts}`) supports revision layout reuse: 6-tier component matching (strongest first), a single rigid transform (translation plus quarter turn, no scale, no mirror) fitted on fixed anchors or outline center, a delta report (added, removed, changed footprints, changed nets), and three variants (keep legal reference poses, repack with pull toward reference, or ignore reference). HyperRoute item 46 is strictly reference-free for evaluation and provides no revision-reuse mode.

**Do.**
- Add a standalone opt-in layout-reuse mode in `src/placer.cpp`, `src/placement_io.cpp`, and `src/cli.cpp` (strictly isolated from item 46/61's reference-free evaluation path) with 6-tier matching, single rigid transform fitting, delta JSON emission, and the three reuse variants.

**Tests.** Catch2 tests for a board revision pair (matched legal poses preserved, added parts placed legally, unfittable parts named, delta JSON verified, `1t == Nt` determinism) and proof that item 46's reference-free outputs remain byte-identical.

**Done when.** Revision pairs preserve legal matched relative poses, added parts legalize cleanly or report exact fit failures, delta JSON lists added/removed/changed parts, output is `1t == Nt` deterministic, and item 46's reference-free inputs stay byte-identical.

### 102. Placement intent audit with measured values

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** **Partly met.** A topological switching-node check is merged (`is_topological_switching_node` in `src/region_infer.cpp`). The audit with measured values is open.

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `src/pcb/intent/critical.ts`, `src/pcb/verify/checkers/placement-intent.ts`; `copperbench` `scripts/lib/layout.ts` `loopArea`) classifies 14 electrical placement relations (including decoupling, bootstrap, crystal, hot loop and output chain), identifies unnamed switch nodes from topology, and audits measured vs permitted values for hot-loop area through loop pads, chain order and detour, crystal-to-edge distance, radio-module edge placement, and foreign-block hull intrusion. HyperRoute's `region_infer` provides weights and decoupling distance but lacks bootstrap classification and these measured placement-intent checks.

**Do.**
- Extend `src/region_infer.cpp` with bootstrap and topology-inferred unnamed switch-node classification.
- Add read-only measured placement-intent checks (hot-loop area, chain order/detour, crystal edge distance, radio edge placement, and foreign-block hull intrusion) to `src/board_audit.cpp` and `src/audit_report.cpp`.

**Tests.** One synthetic failing fixture per check, exact/bounded loop-area pad-choice tests, unnamed-pin buck-converter switch-node topology test, and label agreement against the item 47 corpus.

**Done when.** Each synthetic breaking fixture triggers its exact audit finding with measured and permitted values, loop-area evaluation is exact or explicitly skipped, unnamed buck switch nodes infer from topology, and inferred classes match independent labels on the item 47 corpus.

### 103. Connector edge and mating-face placement rules

**Status:** open

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `openspec/changes/add-pcb-layout-framework/adr/0013-connector-edges.md`, `src/pcb/engines/legalize.ts` `matingFace`, `placeMechanical`) derives a board edge for each connector from its block region, detects the mating face from asymmetric footprint body overhang (e.g. USB-C receptacle), rotates that face outward, and places the part at `copper-to-edge + 250 µm` while leaving vertical pin headers unrotated, excluding push-buttons with connector-style references, and preserving locked parts and stated intent. HyperRoute's floorplan currently has block keys only.

**Do.**
- Extend the floorplan schema and legalizer (`src/placer.cpp`, `src/placement_io.cpp`) with connector edge derivation, overhang mating-face outward rotation, and edge clearance placement, scoped strictly to `--place all` or off-board parts per decision 35.
- Record each derived edge and its reason (including vertical pin header skips) in the placement report.

**Tests.** Catch2 tests covering derived connector edges, asymmetric overhang outward rotation, vertical pin header preservation, push-button exclusion, stated-intent priority, and exact bit-level preservation of locked connectors.

**Done when.** Unspecified connectors derive an edge with provenance in the place report, asymmetric overhangs face outward, vertical headers and push-buttons behave as specified, and locked connectors stay unchanged to the last digit.

### 104. Input pre-flight check with stable refusal codes

**Status:** done 2026-12-19

**2026-12-19, [PR #298](https://github.com/lfarrand/hyperroute/pull/298).** Use
`--preflight --input board.kicad_pcb` for a read-only check. Item 164 can use the same
[refusal codes](../README.md#check-the-board-before-routing). The check compares pad nets
with the numeric board net table when present. It has no schematic input. A missing
courtyard or a footprint without pads can be intentional.

Tests cover each code, multiple faults, clean input, protected paths and a board write
that failed after the session succeeded. On Windows, a separate unit test compared the
CLI at `345e8540` with the new CLI on a synthetic two-pad board. Both used the same
router library. The sessions matched byte for byte (281 bytes, SHA-256
`91c990a811c1aa7cb8c1aeb79dc4a87b2647e00faa4e1b58440b1d5f26bbaccb`).
This test did not run a KiCad round trip.

**Added 2026-12-20 (`ai-pcb-layout-boards` research).** Include a stable refusal code when a `.kicad_pcb` carries a KiCad `10.99` nightly version header such as `(version 20261031)` (emitted by `Sprocket`, `Backplane` and `Cathode` before `kicad-cli pcb downgrade`), naming the version and telling the caller to downgrade to KiCad `10.0` (`20260206`). Item 187 adds resolved rule-coverage checks (`preflight.unmatched-netclass-pattern`) to this vocabulary.

**Added 2026-12-16 (Sculta trawl, [SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md)).** Sculta writes one JSON object even when it fails. Here a failure is text on standard error, and exit code `1` is documented as "error (nothing written)". Writing `ok: false` with a stable code and a message to `--report` on a run-time error would let a calling tool read the reason. It changes that documented contract, and Lee agreed to it on 2026-12-16: with `--report`, a run-time error writes the report with `ok: false`, a stable code and a message; the exit code stays `1`; and the exit-code line of the usage text and of `README.md` changes in the same pull request to say that only the report is written.

**2026-12-17.** On failure identify the input revision, affected object and any completed outputs. Test pre-flight refusal before creating files and a later failure after one output succeeds. Never describe a partial write as a completed run. Share stable refusal codes with item 164.

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `src/pcb/verify/checkers/preflight.ts`, `specs/pcb-verification/spec.md`) runs one read-only input check before any engine starts, reporting stable refusal codes (`preflight.courtyard`, `preflight.annular`, `preflight.pad-count`, `preflight.unconnected-pin`, `preflight.outline`, `preflight.parity`, `preflight.stack`, `preflight.utilisation`) naming the offending part or net. HyperRoute holds these facts across separate readers without a single pre-route verdict.

**Do.**
- Add a read-only CLI pre-flight option (`src/cli.cpp`) over the existing `kicad_pcb`, `placement_io` and `dru_rules` readers that prints all input faults with stable codes and exits with a fixed non-zero code before routing starts.

**Tests.** One targeted fixture per refusal code proving exact single-code isolation, plus clean-board verification confirming zero faults and byte-identical routing.

**Done when.** The pre-flight option emits all faults with stable codes and exits cleanly, every code has an isolated regression fixture, and clean boards route byte-identically.

### 105. Copperhead golden microboards as a third test corpus

**Status:** done 2026-12-19

**Why.** Copperhead (`313cc2a6`) and `copperbench` supply 18 small boards under Apache 2.0.
Each `expected.json` file identifies a fault or a set of connections for a test.

**Do.**
- Import the 18 Apache-2.0 microboards under `bench/corpus/` with a checked manifest recording source commit, licence and SHA-256 of every file (following `AGENTS.md`'s corpus rules).
- Wire automated verifier and router tests in `tests/python/`.

**Tests.** Manifest integrity test, verifier fault-matching test (each seeded short/open/clearance fault reported with zero false positives), and router completion + `0` new KiCad DRC check on `completion`, `four-layer` and `six-layer`.

**Done when.** The corpus manifest tracks commit, licence and SHA-256, HyperRoute's verifier matches every seeded fault with no spurious faults, and the router completes `completion`, `four-layer` and `six-layer` with `0` new KiCad DRC violations.

**Result (2026-12-17).** The [manifest](../bench/corpus/copperhead/PROVENANCE.json) covers all 83 source files.
The [tests and reports](../bench/sweeps/2026-12-17_item105-copperhead/README.md) cover all 18 inputs.
The native checks found the short, open and clearance faults with no extra reports.
KiCad 10.0.9 confirmed 14/14, 14/14 and 21/21 connections and no new DRC errors.
The two benchmark suites have no new boards.

**Result (2026-12-19).** The [repeat check](../bench/sweeps/2026-12-19_item105-verifier/README.md)
matched the faults in the frozen files. The test adapter checks the nearest copper gap,
the nearest group pair, the largest distance from the anchor and the capacity of each cell.
The separate supply and placement audits keep their original results.
The native verifier now uses the corner radii. Its reports matched the DSN reports on all
three saved sessions. KiCad 10.0.9 found no open connections or DRC errors.
The test adapter supports these fixtures only. Item 102 covers the general intent audit.

### 106. Metamorphic degradation tests for post-route audits

**Status:** open

**Why.** Copperhead (`issue-141-layout-quality`: `docs/src/content/docs/reference/layout-rules.md`) verifies audit monotonicity by degrading a reference board in four systematic ways (moving decoupling capacitors `15 mm`, narrowing a power net, shuffling placement, deleting the ground zone) and asserting that each change worsens the named metric and that deleting a checked component never improves the verdict. HyperRoute's item 71 tests one fixture per hazard but has no metamorphic monotonicity suite.

**Do.**
- Add metamorphic degradation tests in `tests/test_board_audit.cpp` and `tests/test_audit_report.cpp` covering all four degradations plus the deletion-must-not-improve invariant.

**Tests.** Catch2 assertions verifying strictly worse audit findings on each degraded board and ensuring deleting decoupling capacitors never produces a better verdict than misplaced capacitors.

**Done when.** All four degraded boards produce strictly worse audit findings on the named metrics and deleting checked parts never improves the audit verdict.

### 107. IPC-D-356 pad oracle for native `.kicad_pcb` reader

**Status:** done 2026-12-19

**Result.** The [29-board check](../bench/sweeps/2026-12-19_item107-ipcd356/README.md)
compared 13,041 C++ pad centres with KiCad 10.0.9. The largest upper bound was
899 nm. The original netlists contained 12,668 pads. For 373 mask-only or
paste-only pads, the check added copper on temporary copies to obtain records.
Four export origins resolve the 2.54 µm format step. The check reports the first
pad that fails. Use `--ipcd356 --kr-tests PATH --strict`.

**Why.** The native reader calculates pad positions from footprint transforms. KiCad can export pad centres independently in IPC-D-356 format.

**Do.**
- Extend `tools/native_roundtrip_check.py` (and `tests/python/`) to export IPC-D-356 via `kicad-cli` and cross-check every pad center from HyperRoute's native reader across all 29 boards, reporting the first disagreeing pad.

**Tests.** Unit tests for IPC-D-356 parsing (rotated footprints, back-side parts, slotted holes) and a live 29-board KiCad verification run.

**Done when.** Across all 29 boards (including rotated, back-side and slotted pads), every native-reader pad center agrees with KiCad's IPC-D-356 record within `1 µm`, and any mismatch names the first disagreeing pad.

### 108. Checker disagreement ledger between verifier and KiCad DRC

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `Violation` in `include/kr/router.hpp` carries a description, two nets and a position, and no measured distance: the ledger cannot compare distances until it does.

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `specs/pcb-verification/spec.md`, `docs/src/content/docs/concepts/routing.md`) assigns one authority per rule domain and records a `checker_disagreement` event whenever two checkers disagree (finding `0.8 µm` to `30 µm` clearance discrepancies on Freerouting). HyperRoute counts new KiCad DRC violations but does not record copper where `verify_routes()` and KiCad DRC disagree.

**Do.**
- Record `verify` vs KiCad DRC disagreements (listing the copper item and both measured values) in `tools/kicad_roundtrip.py` and `tools/bench_history.py`, and surface per-board disagreement counts in `docs/BENCHMARK_HISTORY.md`.

**Tests.** Python unit tests including a fixture with a known `5 µm` arc clearance discrepancy producing exactly one ledger entry, plus `test_tools.py` updates.

**Done when.** Benchmark records log every `verify` vs KiCad DRC disagreement with both measured values, `docs/BENCHMARK_HISTORY.md` displays per-board counts, and the `5 µm` arc fixture emits one ledger entry.

### 109. Canonical board-facts text view for `git diff`

**Status:** open

**Why.** Copperhead (`main` `f6a29b36`: `docs/src/content/docs/reference/cli.md` `pcb textconv`, `src/pcb-ir/textconv.ts`) prints one deterministic board fact per line in fixed canonical order (outline, copper layers, one line per footprint, copper digest per net, one line per zone) so a moved footprint changes one line and S-expression reordering changes zero lines. HyperRoute has no `textconv` view for `.kicad_pcb` diffs.

**Do.**
- Add a read-only CLI mode (`src/cli.cpp`, `src/kicad_pcb.cpp`, documented in `README.md`) that emits canonical per-line board facts and documents the two `git` settings to register it as a `diff` `textconv` driver.

**Tests.** Catch2 tests proving a reordered `.kicad_pcb` produces an identical text view and a single moved via changes only its net's digest line, plus `tools/check_options.py`.

**Done when.** Reordered `.kicad_pcb` files produce identical output, moving one via changes only its net line, `README.md` documents the `git` diff driver setup, and `check_options.py` passes.

### 110. Environment diagnostic report with `--doctor`

**Status:** open

**Why.** Copperhead (`main` `f6a29b36`: `docs/src/content/docs/reference/cli.md` `doctor`, release `v0.15.1`) checks every tool and KiCad function required before a command starts so users do not get a false "ready" report followed by a routing failure. HyperRoute has host-dependent capabilities (large pages, AVX-512 dispatch, GPU backend, KiCad CLI/IPC server) with no single diagnostic command.

**Do.**
- Add `--doctor` to `src/cli.cpp` (reading `page_alloc`, SIMD dispatch, GPU availability, and KiCad CLI/IPC readiness) that prints one `ok` / `info` / `fail` line with reason per capability, performs zero network requests and writes zero files, and returns non-zero only when a required item fails.

**Tests.** Catch2 CLI tests verifying output format, exit codes on required vs optional failures, zero file writes, and `tools/check_options.py`.

**Done when.** `--doctor` reports every host capability with status and reason, makes no network call and writes no file, returns non-zero only on required failures, and passes `check_options.py`.

### 111. Copperhead out-of-process engine adapter for HyperRoute

**Status:** open

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `schemas/pcb/EngineManifest.schema.json`, `src/pcb/engines/routers/freerouting/adapter.ts`, `adr/0010-more-routers.md`) wraps external routers behind a manifest contract and runs copyleft engines as separate processes via DSN/SES. Because HyperRoute reads DSN and writes SES under AGPL-3.0-or-later, a thin adapter lets Copperhead and `copperbench` benchmark HyperRoute head-to-head against Freerouting without touching router code.

**Do.**
- Add a HyperRoute `EngineManifest` and thin out-of-process adapter script under `tools/` plus registration instructions in `docs/OTHER_ROUTERS.md`.

**Tests.** Schema validation test against `EngineManifest` fields and end-to-end check routing Copperhead's `completion` microboard cleanly.

**Done when.** The manifest declares HyperRoute as deterministic with its layer and via limits, the adapter routes the `completion` microboard cleanly for Copperhead's verifier, and `docs/OTHER_ROUTERS.md` gives the registration steps.

### 112. Designer-parity route survey across all 29 boards

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** The code that strips routed copper is `strip_for_routing` in `tools/kicad_roundtrip.py` and `strip_pcb_text` in `tools/kicad_noswig.py`.

**Why.** Copperhead (`main` `f6a29b36`: `docs/src/content/docs/reference/routing-survey.md`, `scripts/routing-survey/{compare.py,measure.py,prep.py}`) strips published boards (including teardrops, copper shapes on nets, and pour fills), routes them again, and compares five route-quality metrics against the human designer's board: minimum/median/maximum track width, share of length `>= 0.4 mm`, count of nets routed narrower than the designer, inner-layer length share, and via ratio. HyperRoute benchmarks vias, length, segments and acute angles, but does not measure designer width or layer parity.

**Do.**
- Extend `tools/compare_routes.py`, `tools/bench.py`, and `tools/bench_history.py` to strip teardrops/net copper shapes/pour fills cleanly, compute all five designer-parity metrics for both designer and HyperRoute boards, and display them in `docs/BENCHMARK_HISTORY.md` across all 29 boards.

**Tests.** Unit tests in `tests/python/test_tools.py` for metric computation and enhanced strip completeness, plus a 29-board PC benchmark check.

**Done when.** Benchmark records emit all five metrics for designer and HyperRoute boards, stripping removes teardrops/net copper shapes/pour fills, and `docs/BENCHMARK_HISTORY.md` shows all 29 boards.

### 113. Harness self-test with empty, designer and offline rescore modes

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `tools/paired_bench.py` already has `--mode`, and `tools/connectivity_score.py score-snapshot` already scores a saved snapshot with no KiCad: build on both.

**Why.** `copperbench` (`README.md`: `--mode noop`, `--mode gold`, `--rescore`) validates its scoring harness without invoking any router: an empty (`noop`) run must fail every discriminating check, a designer (`gold`) run must pass every check, and `--rescore` recomputes stored records offline. HyperRoute currently has no gate proving that its connectivity scorer discriminates cleanly on every corpus board.

**Do.**
- Add `--mode noop`, `--mode gold`, and `--rescore` self-test modes to `tools/connectivity_score.py` and `tools/paired_bench.py`, and cover them in `tests/python/`.
- Separate attempts, successes, valid results, clean refusals, crashes, skipped checks and missing exports. Inject a zero-exit run with a missing output and a pair in which both arms fail. Neither may count as a verified match.

**Tests.** Python tests verifying that every stripped corpus board scores `0` new connections in `noop` mode, every complete designer board scores complete in `gold` mode, and `--rescore` reproduces stored verdicts bit-identically.

**Done when.** All three self-test modes pass across the corpus and `--rescore` reproduces identical verdicts from stored records.

### 114. Input-order DSN permutation variance test

**Status:** done 2026-12-19

[The order test](../bench/sweeps/2026-12-19_item114-dsn-order/README.md) used three seeds on each of the eight KiCad demos.
All 24 inputs kept the same declarations. The routed count changed on four boards,
the via count on six and the track length on seven. KiCad 10.0.9 confirmed all
24 routed counts and found no new DRC errors.

**Why.** Copperhead (`pcb-placement` `313cc2a6`: `docs/src/content/docs/concepts/routing.md`) permutes input DSNs to measure order sensitivity and variance. The determinism check uses the same input each time. The order test changes the order of the net and component declarations and measures the effect on routing.

**Do.**
- Add a seeded DSN permutation generator and variance sweep driver in `tools/determinism.py` (recording results under `bench/sweeps/`).

**Tests.** Unit tests for deterministic seeded DSN permutation (preserving exact net/component/pad semantics) and an 8-demo PC sweep reporting routed count, vias and length ranges per board.

**Done when.** The tool emits `N` seeded permuted DSNs and the 8-demo sweep records per-board routed count, via count and wire-length ranges.

### 115. Copperhead parity gaps on existing placement, plane, audit, plan and corpus modules

**Status:** open

**Why.** The 2026-12-16 Copperhead trawl identified 13 concrete sub-capabilities missing from existing HyperRoute items (`43, 46, 47, 54, 61, 67, 68, 71, 72, 93`). Capturing them in one open follow-up item ensures none is lost when items `43`–`72` close:
1. **Item 43 (`pcb-layout-intent/spec.md`):** turn datasheet layout rules with page citations into structured placement constraints.
2. **Item 46 (`preflight.ts`, `intent/language.ts`, `concepts/placement.md`):** per-side board utilization gate (`62%` warn, `95%` refuse); per-part floorplan keys (fixed point, board edge, attachment to a named pin with maximum distance); tiered candidate ranking with tolerance bands (`10%` loop area, `5%` length) and per-candidate reasons.
3. **Item 47 (`intent/subsystems.ts`):** compete each partition source (intent, sheet, nearest anchor, Louvain) as variants scored by a purity metric instead of taking the first source that applies.
4. **Item 54 (`adr/0001-pcbworld.md`):** PCBWorld routability formula, two DRC count modes, and four provenance labels on every report (benchmark version, fab profile, checker versions, budget).
5. **Item 61 (`reuse/critical-route.ts`, `copperheadhq/PCBGolf`):** fast `6–20 s` critical-nets-only routing probe to screen many placement candidates, plus optional compactness score (`bounding volume + 50 * vias + 5000 * copper_layers`).
6. **Items 67 & 71 (`adr/0006-critical-drc-and-profile.md`):** explicit critical vs advisory DRC type lists per fab profile, selecting profile from copper layer count and refusing mismatched profiles.
7. **Item 68 (`specctra-helper.py` `ground_vias`):** automatic stitching pitch from board size (`2–5 mm`) while guaranteeing grid vias never land inside another net's pour.
8. **Item 71 (`checkers/returnpath.ts`):** two-layer return-path metrics (bottom-layer signal length and stitching vias within `5 mm` of each connector).
9. **Item 72 (`src/pcb/evidence.ts`):** include input-board SHA-256 and output-board SHA-256 inside verdict reports (`audit_report` / `routing_plan`) so later checks detect modified boards.
10. **Item 93 (`src/routing-engine/route.ts`):** when wide power-net width loses connections, retry at netclass width, keep the better result, and report nets left narrow.

**Do.**
- Implement each of the 10 grouped sub-capabilities cleanly in its corresponding module (`part_data`, `placer`, `region_infer`, `placement_eval`, `dru_rules`, `power_planes`, `board_audit`, `audit_report`, `routing_plan`, `cli` and benchmark tools) as opt-in extensions or additive report fields so default routing remains `0` new DRC and `1t == Nt` deterministic.

**Tests.** Targeted unit and regression tests for each sub-capability (utilization gate warn/refuse, per-part floorplan keys, partition purity ranking, critical-net probe, fab-profile DRC split/refusal, auto-stitch pitch foreign-pour guard, 2-layer return-path metrics, input/output hashes in verdict JSON, and power-width fallback reporting).

**Done when.** All 13 Copperhead parity sub-capabilities are merged with unit tests, `>= 90%` C++ / `>= 80%` Python changed-line coverage, `0` new KiCad DRC violations on all 29 boards, and `1t == Nt` determinism.

### Phase T: added on 2026-12-16: kicad-pcb-workflow feature-parity candidates (items 116 to 126)

Eleven items (**116 to 126**) from the 2026-12-16 trawl of `hminhphi/kicad-pcb-workflow`
(`7d457ccd`, MIT) and `hminhphi/kicad-power` (`12bd2987`). Every candidate is deduplicated against
`main` (`b95aeeaf`) and plan items `1`–`115`. Because `kicad-pcb-workflow` contains no `.kicad_pcb`
files, every item validates against deterministic synthetic fixtures and our 29-board benchmark
corpus. All standing gates of [AGENTS.md](../AGENTS.md) hold on every item: `0` new KiCad DRC
violations across all 29 boards, `1t == Nt` determinism, `>= 90%` C++ / `>= 80%` Python changed-line
coverage, and `check_options.py` parity for every new CLI switch.

### 116. Audit of foreign copper in power pours (`PourIntrusion`)

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** Item 98, which this section says reports pour cover, is open: that report does not exist yet.

**Why.** `kicad-pcb-workflow` (`skills/pcb-design-workflow/scripts/zone_crossings.mjs`, `references/lessons.md` lesson 21, `skills/pcb-verify/SKILL.md` gate 8 at `7d457ccd`) counts tracks and vias of foreign nets inside power zone outlines (Freerouting placed `217` foreign items inside power pours on the example board). HyperRoute's `--obstacle-zones` prevents new cuts during routing, and item 98 reports pour cover and share, but no read-only audit counts foreign intrusions on an input or routed board.

**Do.**
- Add the hygiene class `PourIntrusion` to `src/board_audit.cpp` and `src/audit_report.cpp` using exact segment-to-polygon geometry (counting through vias on every spanned zone layer).
- Report per-zone intrusion count, length inside the pour, and offending nets; when currents are known, also report the `thermal_dc` minimum cross-section with and without the foreign copper.

**Tests.** Catch2 tests in `tests/test_board_audit.cpp`: a foreign track crossing a pour fully produces `1` intrusion and a cut flag; a foreign through via inside a two-layer zone counts on each layer; a track touching only the clearance band produces `0`; default routing stays byte-identical and `1t == Nt` deterministic.

**Done when.** Exact `PourIntrusion` findings and cut flags pass unit tests, all 29 benchmark boards have recorded intrusion counts, and default routes stay byte-identical.

### 117. Named DC load cases (`--dc-cases`) and linear-density current map

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `--report-html` is written in C++ (`render_unified_audit_html` in `src/audit_report.cpp`), not by `tools/visual_report.py`, and `src/cli.cpp` has no entry to the DC solver.

**Added 2026-12-16 (FYTA trawl, [FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 14).** The entry to the solver that this item adds should serve the thermal solve as well: a JSON report and an exit code of its own, and temperature panels beside the current maps in the HTML report, each labelled as a simulation (decision 39).

**2026-12-17.** Resolve case-specific operating watts per reference. When combined with item 163, test that a case override of zero wins, a missing override inherits the board field and the next case starts from an untouched board. Make the source of each load visible.

**Why.** `kicad-pcb-workflow` (`skills/pcb-current-check/scripts/current_check.py`, `examples/sm3_hat/current_cases.json` at `7d457ccd`) takes a JSON list of named DC load cases (net, reference pad, signed terminal pad currents), reports drop in `mV`, loss in `W`, peak linear current density in `A/mm`, copper area above configurable thresholds (`3.7 A/mm`, `7 A/mm`), worst coordinates, grid pitch, copper-weight source, and renders side-by-side `F.Cu` / `B.Cu` current maps. HyperRoute's `thermal_dc` solves the same physics in `A/mm^2` without named case files, threshold areas, or visual current maps.

**Do.**
- Add `--dc-cases FILE` with strict `schema_version = 1` JSON in `src/cli.cpp` and `src/thermal_dc.cpp`.
- Report linear density (`area density * layer thickness`), copper areas above two configurable thresholds, copper-weight source, and grid pitch beside every peak value; refuse any terminal pad with no copper path to the reference pad.
- Emit one side-by-side SVG current-map panel per case in `--report-html` (`tools/visual_report.py`), labelled `"simulation, not validated against a measurement"`.

**Tests.** Catch2 tests in `tests/test_thermal_dc.cpp`: uniform strip linear density matches `I / W` within `2%`; neck fixture threshold area matches neck area within one cell row; isolated terminal triggers named refusal and non-zero exit; SVG maps are `1t == Nt` byte-identical.

**Done when.** `--dc-cases` passes strip, neck, isolated-terminal and determinism tests, prints grid pitch and simulation disclaimers beside every peak, and renders deterministic SVG map panels in the HTML report.

### 118. Checked width repair of kept copper without rerouting (`--widen-kept`)

**Status:** open

**Why.** `kicad-pcb-workflow` (`scripts/widen_net.mjs`, `fix_clearance.mjs`, `patch_rules.mjs`, lessons 20 and 54 at `7d457ccd`) widens thin power segments to target width, checks DRC, and rolls back only colliding segments (widening `12/20` segments on the example net without rerouting). HyperRoute's closed loop widens and re-routes, and `docs/POWER_CURRENT.md` forbids unchecked width edits, leaving no exact-checked in-place segment widening pass.

**Do.**
- Add opt-in `--widen-kept NET=UM` in `src/router_cleanup.cpp`, `src/current_sizing.cpp`, `src/verify.cpp`, and `src/cli.cpp`: for each segment below target width, compute the largest legal width using the exact clearance checker without moving segment endpoints.
- Place the pass behind `ImprovementGate` and report every remaining thin run with its layer and position.

**Tests.** Catch2 fixture where `12/20` segments have room widens strictly those `12`; `verify_routes()` and KiCad DRC show `0` new violations; `1t == Nt` deterministic; default routes byte-identical when off.

**Done when.** `--widen-kept` widens strictly legal segments in place behind `ImprovementGate`, reports remaining thin runs, passes `verify_routes()` and KiCad DRC with `0` new violations, and leaves default routing byte-identical.

### 119. Coordinate point query for blockers and legal via sites (`--query-point`, `--query-via-sites`)

**Status:** open

**Why.** `kicad-pcb-workflow` (`scripts/route_net.mjs --why`, `--probe`, `scripts/near.mjs`, lessons 27 and 28 at `7d457ccd`) answers coordinate-level questions: what blocks a specific `(x, y)` on a layer, where a net can legally place a via, and what copper lies inside a box. HyperRoute's `--explain-unrouted` explains open pads but cannot query an arbitrary board coordinate.

**Do.**
- Add read-only CLI queries `--query-point NET@X,Y,LAYER` and `--query-via-sites NET@X,Y,R` in `src/cli.cpp`, `src/router_grid.cpp`, and `src/obstacles.cpp`, outputting deterministic JSON naming each blocker's kind, net, pad name, measured distance, and required clearance (without writing any route).

**Tests.** Catch2 tests verifying blocked-point shortfall in `µm`, `"legal"` answer on clear points, exact parity between `--query-via-sites` and brute-force exact clearance checking, and `verify_routes()` clean pass when a via is placed at any reported site.

**Done when.** Both read-only coordinate queries pass exact-blocker and brute-force via-site parity tests, write valid JSON with no route output, and pass `tools/check_options.py`.

### 120. Detour outlier audit and optional re-route gate

**Status:** open

**Why.** `kicad-pcb-workflow` (lessons 31 and 32, `skills/pcb-routing/SKILL.md`, `scripts/gnd_graph.mjs --tie` at `7d457ccd`) catches extreme legal detours (e.g. a `43.5 mm` 4-via leftover and an `81.2 mm` 8-via ground tie; the tie tool now rejects ties `> 10 mm`). HyperRoute reports total wire length and vias but has no per-connection detour-ratio outlier audit.

**Do.**
- Report per-connection routed length, airline length, detour ratio, and via count in `--report` (`src/router.cpp`) and `tools/compare_routes.py`, flagging connections exceeding two configurable limits calibrated from the 29-board spread (alongside designer-copper median, 95th percentile and maximum).
- Add an opt-in post-route gate (`src/router_cleanup.cpp`) that retries flagged connections and keeps only strictly better clean routes.

**Tests.** Catch2 forced-detour fixture confirming exact length, ratio and via count; 29-board spread record vs designer copper; gate regression confirming `0` lost connections and `0` new KiCad DRC violations.

**Done when.** Per-connection detour metrics and 29-board vs designer spreads are recorded, and the opt-in detour gate improves flagged outliers with `0` lost connections and `0` new DRC.

### 121. What-if route without optional parts (`--without-parts`, `--without-dnp`)

**Status:** open

**Why.** `kicad-pcb-workflow` (lesson 22, `skills/pcb-routing/SKILL.md`, `references/owner-defaults.md` at `7d457ccd`) showed that dropping an optional buffer block cut routing time from `13 min` to `< 3 min` and open connections from `56` to `27`. HyperRoute's `--only-parts` routes a subset and `region_infer` reads `dnp`, but no what-if CLI mode quantifies the routing cost of optional or DNP part groups.

**Do.**
- Add report-only `--without-parts REFS` and `--without-dnp` in `src/cli.cpp`, `src/board.cpp`, and `src/region_infer.cpp`: exclude those parts' pads as terminals, skip nets left with `< 2` pads (recording them in `nets_skipped_single_pad`), and report the delta in connections, opens, vias, length and time against the full run without writing a board file.

**Tests.** Congested fixture with an optional block showing fewer opens when excluded, zero new copper on excluded pads, accurate `nets_skipped_single_pad`, `"what-if"` label in JSON, and zero board files written.

**Done when.** Both flags run cleanly in report-only mode, verify zero copper on excluded pads and accurate skipped-net accounting, and pass `tools/check_options.py`.

### 122. Checked manual pre-routes (`--preroute`) and box rip-up (`--reroute-box`)

**Status:** open

**Why.** `kicad-pcb-workflow` (`scripts/board_edit.py`, `examples/sm3_hat/hand_routes.json`, lesson 25, `references/case-study-sm3.md` at `7d457ccd`) feeds locked hand-routed polylines and vias from JSON and rips copper by net within a bounding box, cutting open connections from `31` down to `13`–`15`. HyperRoute keeps existing copper and accepts soft/hard guide polylines, while `--reroute-nets` drops an entire net; no flag ingests exact-checked copper from JSON or rips a net inside a box.

**Do.**
- Add `--preroute FILE` (`schema_version = 1` JSON of polylines, vias, and lock flags) in `src/existing.cpp`, `src/routing_plan.cpp`, and `src/cli.cpp`: validate every segment and via with the exact clearance checker before routing, refuse invalid files naming the exact JSON path, and keep accepted copper locked.
- Add `--reroute-box NET@X0,Y0,X1,Y1` to remove only copper of `NET` whose two endpoints lie inside the box before incremental rerouting.

**Tests.** Catch2 tests: 3-path + 1-via JSON joins pads and stays unchanged; a segment `10 µm` too close to a pad is refused with its exact JSON path; `--reroute-box` removes strictly in-box copper; KiCad DRC shows `0` new violations.

**Done when.** Both flags pass exact validation, box-rip isolation, `check_options.py`, and `0` new KiCad DRC violations.

### 123. Pre-run time and memory estimate (`--estimate`)

**Status:** open

**Why.** `kicad-pcb-workflow` (`skills/pcb-design-workflow/SKILL.md`, lessons 8, 56 and 67 at `7d457ccd`) requires estimating step duration before launching long runs so users know whether a job is normal or stuck. HyperRoute's `--progress` and `--watchdog-s` report during a run, but no option estimates time and RAM upfront.

**Do.**
- Add `--estimate` in `src/cli.cpp` (with coefficients fitted from PC benchmark records under `tools/` and documented in `docs/PERFORMANCE.md`) that prints grid cell count, layer count, connection count, estimated peak RAM, a time range, and the benchmark record IDs used for the fit, in `< 1 s` without routing.

**Tests.** Calibration check across all 29 PC benchmark records verifying actual PC time falls inside the printed range on `>= 26/29` boards, runtime `< 1 s`, and zero route changes.

**Done when.** `--estimate` completes in `< 1 s`, lands within range on `>= 26/29` PC benchmark boards, prints its fit record IDs, and passes `tools/check_options.py`.

### 124. Assembly heat and screw-access placement audit

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `MountingHoleClearance` is already a hygiene finding in `src/board_audit.cpp`, and item 102, which this item depends on, is open.

**Why.** `kicad-pcb-workflow` (`skills/pcb-placement/SKILL.md` rules 4 and 6, `references/owner-defaults.md`, lesson 49, `scripts/stitch.mjs --hole-keep` at `7d457ccd`) checks three practical assembly hazards not covered by item 102's 14 electrical placement classes: small parts too close to high-current solid-pour pads during reflow/hand soldering (`2.7–4.0 mm`), modules covering mounting holes (assembly-order note), and stitching vias intruding into screw-head clearance (`3.3 mm` for M3).

**Do.**
- Add three configurable placement-audit classes (`solder-heat-near`, `hole-covered`, `hole-head-clear`) to the item 102 audit module and `src/placement_io.cpp`, reporting exact distances in `mm` and part names without mutating board files (making `hole-covered` an assembly-sequence note rather than a refusal).

**Tests.** One deterministic fixture per class checking exact distance and part names, 29-board count table, and proof that the audit modifies zero files.

**Done when.** All three assembly audit classes report exact measured distances on targeted fixtures and all 29 benchmark boards, with configurable distance thresholds and zero board mutations.

### 125. Bus airline crossing count and allow-listed equal-part swap

**Status:** open

**Review note (2026-12-16, `main` = `d59a3ce9`).** `src/placer.cpp` already has swap passes (`max_swap_passes`): read what they swap before adding a move.

**Why.** `kicad-pcb-workflow` (`skills/pcb-placement/SKILL.md` rule 3, lesson 48, `README.md` at `7d457ccd`) reordered 12 identical servo headers to match MCU pin order, eliminating every PWM crossing and cutting PWM vias from `16` to `9` (while length rose `502 -> 681 mm`). HyperRoute's `bus_guidance` swaps pins from an allow-list, but `placer` neither reports bus airline crossings nor swaps identical-footprint parts.

**Do.**
- Report `bus_airline_crossings` per bus cluster in the placement report (`src/placer.cpp`, `src/bus_guidance.cpp`).
- Add an allow-listed equal-footprint position-swap refinement move in `src/placer.cpp` that writes every accepted swap to ECO JSON and never swaps unlisted parts.

**Tests.** Synthetic fixture with 6 identical headers in reversed order reports `15` crossings before swap and `0` crossings after swap, scores fewer routed vias under item 61, and performs `0` swaps without an allow-list.

**Done when.** `bus_airline_crossings` and allow-listed equal-part swaps pass unit and routed-via tests, emit ECO JSON, and never swap parts outside the allow-list.

### 126. `kicad-pcb-workflow` parity gaps on existing thermal, plane, rule, audit, pre-flight and survey modules

**Status:** open

**Added 2026-12-16 (FYTA trawl, [FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), rows 5 and 17).** Two additions to the thermal sub-items. Barrel conduction by via kind and bore fill: a filled or plugged via conducts through its fill as well as its wall (area = wall + bore × `k_fill / k_Cu`), and FYTA assumes 25, 15 and 12 µm of plating for blind, buried and micro vias, which are its assumptions and not a standard. And a second solve at run time on a grid one level finer, reporting the largest change per part, so that a result that depends on the grid says so.

**Why.** The 2026-12-16 `kicad-pcb-workflow` (`7d457ccd`) trawl identified 19 concrete sub-capabilities missing from existing HyperRoute items (`42, 45, 46, 47, 49, 52, 65, 67, 68, 71, 92, 93, 98, 102, 104, 108, 112, 115`). Grouping them in one open follow-up item ensures none is lost when earlier items close:
1. **Thermal/DC solver (`item 45`, `item 115`):** model soldered-lead plated through-holes as added conductance (`50 S` / `25 µm` barrel plating); state that peak linear/area current density varies with grid pitch (`0.2 mm` vs `0.1 mm`); report return-current density beneath sensitive parts (MCU, IMU, UART headers).
2. **Copper weight & fab rules (`items 49, 67, 93, 115`):** advise `2 oz` copper when a rail carries `>= 10 A` alongside `1 oz` drop/loss comparison; read and obey `.kicad_dru` `min_resolved_spokes` with a `memberOfFootprint()` regression fixture (noting `A.Parent.Reference` did not match in KiCad 10.0.8); derive minimum track/clearance floors in fab profiles from copper weight (e.g. `0.2 mm` at `2 oz`).
3. **Zones, thermals & stitching (`items 68, 93, 98, 115`):** write `thru_hole_only` zone connect mode (solid SMD, thermal PTH) in `src/kicad_pcb.cpp` / `src/power_planes.cpp`; upgrade individual pads to solid connect when declared pad current exceeds thermal-spoke ampacity; add configurable stitching clearances (`3.3 mm` mounting hole, `1.0 mm` edge, `0.7 mm` foreign zone, `0.6×` pitch between vias, trying island points first); add a cost and count for vias piercing foreign pours alongside item 98's track cost.
4. **Placement & pre-flight checks (`items 42, 46, 47, 65, 92, 102, 104`):** check decoupling capacitor orientation (ground pad facing ground pin/pour); check distance from IMU to buck inductors and high-current copper (`15–20 mm` configurable); include opposite-side PTH pads (`+0.4 mm`) in overlap checks with an intended-overlap allow-list; add `preflight.editor-lock` refusing native writes when `~<name>.kicad_pcb.lck` exists.
5. **Audits, DRC localization & survey reports (`items 52, 71, 108, 112`):** localize KiCad DRC zone violations to the nearest pad of the net instead of the first zone corner; add a per-net-group before/after length and via table in designer-parity surveys; list joined power-net thin runs (layer, narrowest width, length, bounding box, marking runs on the sole path to a load); add `checks_not_run` to verdict JSON; extend `SilkscreenHazard` for text under a part body and text height `< 0.8 mm`.

**Do.**
- Implement these 19 sub-capabilities across `thermal_dc`, `dru_rules`, `power_planes`, `kicad_pcb`, `board_audit`, `audit_report`, `placer`, `placement_io`, and `tools/compare_routes.py` as opt-in extensions or additive report fields, keeping default routing `0` new DRC and `1t == Nt` deterministic.

**Tests.** Targeted unit and regression tests for every sub-capability (soldered-lead conductance, `min_resolved_spokes` + `memberOfFootprint()`, `thru_hole_only` round-trip, spoke-ampacity solid upgrade, stitching limits, foreign-pour via piercing, capacitor orientation, IMU spacing, opposite-side PTH overlap, `.lck` lock refusal, zone DRC nearest-pad localization, thin-run listing, `checks_not_run`, and `< 0.8 mm` / under-body silkscreen hazards).

**Done when.** All 19 sub-capabilities merge with unit tests, `>= 90%` C++ / `>= 80%` Python changed-line coverage, `0` new KiCad DRC violations on all 29 boards, and `1t == Nt` determinism.

### Phase U: added on 2026-12-16 (evening): the ten-track research round (items 127 to 149)

Twenty-three items (**127 to 149**) from the ten Parallel CLI deep-research reports of 2026-12-16
([research/parallel-deep-research-2026-12-16/](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md)), each read against
`main` (`d59a3ce9`) and items `1`–`126` before it was written down. A report is named by its number:
`REPORT-01` is completion, `02` the literature of 2025–2026, `03` the autorouter landscape, `04`
constraints, `05` the KiCad platform, `06` large public boards, `07` route quality, `08` verification,
`09` automatic configuration and `10` very large boards.

**The evidence rule of this phase.** No figure from a report is a result here: where an item quotes
one, it says "reported". An item that changes routes starts with a measurement on our boards and has
a **Kill** line: the result below which it is recorded as not kept, in the item and in
[AGENTS.md](../AGENTS.md)'s ruled-out list. All standing gates hold on every item: `0` new KiCad DRC
violations on all 29 boards, `1t == Nt` determinism, expansions-based budgets, `>= 90%` C++ and
`>= 80%` Python changed-line coverage, `tools/check_options.py` for every new switch, and timing only
on Lee's PC under the Step M2 protocol.

### 127. Continuous-geometry pad-access audit of every open connection

**Status:** done 2026-12-19

The [offline audit](../bench/sweeps/2026-12-19_item127-pad-access/README.md) checks all 778 open connections in `pc/0034` and `krt-boards/0027`. One pad is `grid-only`, 58 are `walled`, none need a permitted neck-down and 719 are `other`. All 36 pads without a grid terminal have a result. The single exit is below the 20 required by item 128. Item 131 can test lane order on the 69 of 90 rows with a blocker in the same bus. Item 183 can use the pad identities. For K2, test removal of the local blockers on the 13 rows with an exit only on the bare board in this search. All 30 demo pads have full-width exits. C10 must check the rest of each path.

KiCad 10.0.9 found no new errors on copies with a short track at Haasoscope U3-C3 or RP2350 RN1-2. Both connections stayed open. K2 still needs a branch repair and a check of both trees. The cause at ULX3S AE1-1 stays unknown. The five changed default reports have no detailed blocker counts. The [local clearance checks](../bench/sweeps/2026-12-19_item127-pad-access/interference.csv) identify interfering nets for all 13 bare-board exits. On OrangeCrab U3-B15, `ECP5_VREF` blocks all 21 samples. GND blocks 15 of 64 at Haasoscope U3-C3. All 45 at ULX3S AE1-1 are clear. These samples do not establish why a search failed.

**PR review (2026-12-17).** For #263, start at U3 on `haasoscope_pro_max_test` (80 fine-pitch rows, 46 naming GND). Hand the first legal local branch repair to K2 and check both affected trees in KiCad. For `ulx3s` AE1-1 on `/usb/ANT_433MHz`, test a single-pad footprint with no pitch estimate. Leave the cause unknown unless clearance or blocker evidence resolves it. Item 172 handles the unmatched Glasgow edge separately.

**Why.** `krt-boards/0019` leaves 756 connections open and `pc/0026` leaves 32. Step K1's cause ledger (PR `#154`) was made on `krt-boards/0008`, where 1,045 were open; three fixes have merged since (`#168`, `#198`, `#235`), and #263 now accounts for the 788 that remain. By board: `haasoscope_pro_max_test` 210, `orangecrab_ext_pll` 188, `ulx3s` 138, `glasgow_revC` 69, `rp2350_fpga_eensy_prePlane` 46, the four `fb_t2q` boards 90, `watchy` 14, `esp_prog` 1, `video` 26, `StickHub` 4, `interf_u` 2. [REPORT-01](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md) ranks one check first: does a pad that the grid cannot reach have a legal connection in continuous geometry? The hypothesis is that for boxed-in and fine-pitch pads the grid is the limit, not the board.

**Do.**
- Start with the 29-board ledger from item 41 ([PR #263](https://github.com/lfarrand/hyperroute/pull/263)). Check the board inputs, rules and default sessions against `main`. If the ledger is missing or those inputs or sessions have changed, generate the missing or affected rows with `tools/gap_report.py`. Keep one cause for each open connection and reconcile the totals with KiCad on all 29 boards.
- For each open connection whose cause is pad access, test with exact geometry, not on the grid, whether a legal stub at the net's width leaves the pad for free space or a free grid node on any allowed layer. Use the exact clearance checker and keep the 10 µm margin. Give each pad one class: `grid-only` (a legal exact stub exists and the grid offers no terminal), `walled` (no legal exit at the net's width), `neck-down` (legal only at a narrower width the rules allow) or `other`.
- Report the counts by board and by pad kind. Change no route.

**Tests.** A pad boxed in but for a legal exit that lies between grid nodes is `grid-only`; a pad walled on every side is `walled`. Default routes stay byte-identical.

**Done when.** The ledger for every open connection on the 29 boards is filed under `bench/sweeps/` with its replay command, and the counts of `grid-only`, `walled` and `neck-down` are stated. The result decides items 128 and 131 and Step K2's next cause, and its demo rows feed the remaining Step `C10` fixes in item 41.

### 128. Off-grid legal pad stubs and compatible access patterns

**Status:** open

**Why.** If item 127 finds `grid-only` pads, the connection exists and the router cannot see it. [REPORT-01](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md) points to pin-access planning in detailed routers for chips (TritonRoute): legal access points for each pin are computed before routing, and the patterns of neighbouring pins are chosen together so that one pin's stub does not close its neighbour's exit. Here, Step R4's off-grid pad contact, Step K2's `plan_no_terminal_pad_access()` and the escape planner each choose for one pad at a time. That neighbours block each other is a hypothesis.

**Do.**
- For each `grid-only` pad, make a small set of exact-legal stubs in a fixed order (direction, layer, length).
- Choose one stub per pad so that the stubs of one component are legal together, by a deterministic rule, and reserve them as terminals before negotiation.
- Put it behind an opt-in switch first (`--access-patterns`).

**Tests.** Two neighbouring boxed-in pads whose only exits cross: the pass picks the compatible pair. `1t == Nt`. Off, routes are byte-identical.

**Kill.** If item 127 counts fewer than 20 `grid-only` open connections across the 29 boards, close this item with that count. If the pass recovers fewer than 10 net KiCad-clean connections across the 29 boards, or any board loses one, it is not kept.

**Done when.** Kept with both PC records at `0/29` new DRC, or recorded as not kept with the counts.

### 129. Transactional bounded shove as a repair move

**Status:** open

**Why.** The source has no shove: `grep -ri shove src include` finds nothing. Item 53's text asked for a trial of Waffle's local shove; what merged under it (`#239`) is a witnessed-neighbourhood approach and bounded regional repair, which re-route a blocker and do not displace it. The one measurement here is another router's ([Waffle controls](../bench/sweeps/2026-11-27_waffle-routing-quality/all29/README.md#four-waffle-v2-controls)): shove gained one clean connection on `interf_u`, and on OrangeCrab 19 connections with 23 new track-width errors. [REPORT-01](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md) ranks a transactional shove third, after KiCad's interactive router ([`pns_shove.cpp`](https://github.com/KiCad/kicad-source-mirror/blob/master/pcbnew/router/pns_shove.cpp)): moved copper is committed whole or not at all.

**Do.**
- Add one repair move in `src/router_repair.cpp`: for an open connection held by one or two blockers of our own routed copper, move the blocking segments sideways by a bounded offset (a few grid cells, a few segments), check every moved and inserted segment with the exact checker (clearance and the width floor), and commit all of it or none.
- Never move locked copper, copper that was on the board before the run, or a net out of scope. Charge the move to the same expansions allowance as the other repairs.
- Opt-in switch; report attempts, verified recoveries and rollbacks apart from the router's own count.

**Tests.** A movable blocker beside an identical locked one: only the first moves. A moved segment below the width floor is rolled back. `1t == Nt`. Off, routes are byte-identical.
Test a segment whose midpoint move creates a short but whose endpoint move clears the blocker. Check the affected and neighbouring pad groups, including the unchanged copper after rollback.

**Kill.** Fewer than 10 net KiCad-clean connections gained across the 29 boards, or any board loses one: not kept, and added to the ruled-out list with the numbers.

**Done when.** Kept with both PC records at `0/29` new DRC, or recorded as not kept. It shares `src/router_repair.cpp` with items 82 and 94: whichever lands second adapts.

### 130. Scoped unroutability explanations from bounded window models

**Status:** open

**Why.** Item 82's Track B (`#229`) is a bounded conflict solver that returns a minimal unsatisfiable core, and no routing phase calls it yet. Once it is wired in, the core is an explanation: these nets cannot all take any of the candidates tried in this window. [REPORT-01](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md) and [REPORT-02](research/parallel-deep-research-2026-12-16/REPORT-02-literature-2025-2026.md) (sliding-window selection among candidate routes) both warn about the wording: a bounded model that finds no solution proves nothing about the board.

**Do.**
- After item 82 wires Track B behind an option, give for each connection still open, in `--report` and `--explain-unrouted`, the core: the nets, the cells, tracks or vias they contend for, the window and the number of candidates per net.
- Fix the words. The report says "no solution among K candidates in this window". It says "no path" only where a search of the bare board proves it.

**Tests.** A fixture with a known three-net core reports exactly those nets. A wording test fails on "unroutable" or "infeasible" without a bare-board proof. `1t == Nt`. No route changes.

**Done when.** Every open connection on the 29 boards has a core or a stated reason none was computed, and the wording test is in CI.

### 131. Bus lane-order alternatives on the 2-layer `fb_t2q` boards

**Status:** open

**Why.** The four `fb_t2q` boards are one design under four rule sets and hold 90 open connections (24, 24, 21 and 21; each routes 115 to 118 of 139). [REPORT-01](research/parallel-deep-research-2026-12-16/REPORT-01-completion.md) suggests that on a two-layer bus board the order in which a bus's members take their lanes decides whether the last ones fit, and that a small fixed set of orders, tried inside the budget, finds one that does. It is a hypothesis. `bus_guidance`, `escape_lanes` and `--bus-corridors` each fix one order today.

**Do.**
- Measure first, from item 127's ledger: how many of the 90 are members of a bus blocked by another member of the same bus.
- If that is at least 30, add opt-in alternatives per bus (reversed, outside-in, by position along the pad row), each tried within the expansions budget, the best kept by a fixed ranking.

**Tests.** A fixture with a bus whose default order strands its last member and whose reverse order completes. `1t == Nt`. Off, routes are byte-identical.

**Kill.** Fewer than 30 of the 90 are bus-order cases: close with the count. Fewer than 8 KiCad-clean connections gained over the four boards, or a loss on any of the 29: not kept.

**Done when.** Kept with the KRT record at `0/21` new DRC, or recorded as not kept.

### 132. Public large-board corpus from permissively licensed designs

**Status:** open

**PR review (2026-12-17).** Check #160’s candidates for a permissively licensed six-layer or larger design. If adding a separate held-out case, deduplicate it against all development suites with `tools/heldout_corpus.py` and record its licence and hash in the held-out manifest. Keep any board used for development out of the sealed evaluation.

**Why.** The largest board in the gate is `video` at 1,458 connections; the largest KRT board is `ulx3s` at 827. Scaling beyond that was measured on tiled copies of `video` (Step S14), which repeat one neighbourhood. Item 5, Lee's boards, is blocked. [REPORT-06](research/parallel-deep-research-2026-12-16/REPORT-06-large-public-boards.md) lists routed KiCad designs it reports as Apache-2.0, among them a Jetson AGX Thor baseboard (10 layers; reported 1,423 nets and 5,061 pads), a Kintex K410T board (10 layers), DDR4 and DDR5 RDIMM testers (12 layers), a PolarFire module (14 layers) and an LPDDR4 test board with a 0.8 × 0.65 mm BGA. That five of the repositories exist was checked on 2026-12-16; the counts and licences were not. The report found none shown to exceed 2,000 connections by our counting.

**Do.**
- Import six to eight boards at pinned commits into `bench/corpus/large/`, each with its licence file, source address, commit and SHA-256. Read the licence file of each before copying: Apache-2.0, MIT, BSD, CC0 and CERN-OHL-P are taken; CERN-OHL-S and -W, CC-BY-SA and GPL are not.
- Count connections our way and state the grid cells and layers of each board.
- Make a first record, `large-boards/0001`, on the PC at default settings under a stated time cap. It is a fourth series beside the demos, the KRT boards and the held-out corpus, and not a gate.

**Tests.** The corpus tool refuses a board with no licence file or a licence outside the list. The manifest's checksums match.

**Done when.** The manifest and the record are filed with completion, new DRC, time and peak memory per board, and `docs/BENCHMARKS.md` describes the series. It does not replace item 5: Lee's boards stay the bar for Step `W5`.

### 133. External benchmark adapters (Koppar `autorouter-bench`, `pcb-corpus`, PCBWorld-Bench)

**Status:** open

**Why.** Every comparison so far is on our own 29 boards. Three public suites exist ([REPORT-03](research/parallel-deep-research-2026-12-16/REPORT-03-autorouter-landscape.md), [REPORT-06](research/parallel-deep-research-2026-12-16/REPORT-06-large-public-boards.md); existence checked, figures reported): [Koppar `autorouter-bench`](https://github.com/Koppar-AI/autorouter-bench) (eight pinned boards and a 25-board set, KiCad as referee, a 1,200 s cap), [`pcb-corpus`](https://github.com/punkfab/pcb-corpus) (235 boards of one to four layers) and [PCBWorld-Bench](https://github.com/LGAI-Research/PCBWorld) (679 boards; item 54's decision record already holds its scoring rule; its engine is GPL-3.0, so it runs out of process only).

**Do.**
- Add `tools/external_bench.py`: fetch a suite at a pinned commit into a scratch folder outside the repository, export each board with the SWIG-free harness, route at default settings under the suite's own cap, and score twice: by the suite's rule and by ours (new KiCad DRC violations by identity).
- File each run under `bench/sweeps/` with its replay command, the checker version and the cap. Copy no board into the repository.

**Tests.** The adapter's scoring on a two-board fixture matches hand-computed values under both rules.

**Done when.** One pinned run per suite is filed, `docs/OTHER_ROUTERS.md` has the table with both scores, and each board we do not complete has a cause from item 127's tool.

### 134. Variant performance matrix, oracle and sealed hold-out protocol

**Status:** open

**PR review (2026-12-17).** Include `--parallel-astar` on all 21 KRT boards alongside the eight demos before considering promotion (#258). Treat the earlier four-board study as a screen. For soft keep-away, use targeted partner fixtures from #264 as well. None of the default 29 cases exercises the race.

**Why.** Several opt-in variants have measured gains and losses that differ by board: `--portfolio N` (`+40` clean connections over 11 boards), `--pass-rollback` (`+7` on one board, `0/29` regressions), `--prune-unroutable` (`+12` net, `-8` on `orangecrab_ext_pll`), `--parallel-astar`, `--global-route`. No table says which variant is best on which board, nor what a choice of the best variant per board would gain, which is the most any selector could gain. [REPORT-09](research/parallel-deep-research-2026-12-16/REPORT-09-auto-configuration-learning.md) puts that table first and a sealed hold-out second, so that a choice is not fitted to the 29 boards. Item 54's 17-board held-out corpus (`bench/corpus/heldout/`) exists and no rule says when it may be run.

**Do.**
- Add `tools/variant_matrix.py`: a fixed list of variants on all 29 boards on the PC, recording KiCad-clean connections, new DRC, vias, expansions and time. File it as a sweep.
- Compute the single best variant, the per-board oracle and the gap between them.
- Write the protocol into `docs/BENCHMARKS.md`: the 29 boards are for development; the 17 held-out boards are run only for a final yes or no on a proposed default, and each such run is logged. The four `fb_t2q` boards count as one group in any split.

**Tests.** The matrix tool on a three-board, two-variant fixture gives the hand-computed oracle.

**Kill.** If the oracle gains fewer than 15 KiCad-clean connections over the default across the 29 boards, item 135 is closed as not worth building.

**Done when.** The matrix, the oracle figure and the protocol are merged.
Record per-board gains and losses even when the aggregate improves. Count skipped, failed and unverified attempts separately from valid comparisons, as in item 113.

### 135. Verified incumbent-plus-variant portfolio and conservative selector

**Status:** open

**Why.** [REPORT-09](research/parallel-deep-research-2026-12-16/REPORT-09-auto-configuration-learning.md): a portfolio whose first attempt is exactly the default run at its full budget, and which takes a variant's result only when verification shows it better, cannot complete fewer connections than the default. `--portfolio N` (`src/router_portfolio.cpp`) already keeps the best of N attempts by a fixed ranking; its attempts are not the measured variants of item 134.

**Do.**
- Make attempt 0 bit-identical to a run without the switch, and draw the other attempts from the top variants of item 134's matrix.
- Exclude unverified candidates, new violations and lost existing pad connections before ranking by open connections, vias and length. Report rejected arms, the winner and the gap to the oracle on the same split.
- Only if item 134's oracle gap justifies it, add a selector that reads static features of the board (layers, pad pitch, density) from a fixed table. No learned model enters the default path.

**Tests.** Attempt 0 is byte-identical to the default. `1t == Nt`. No board of the 29 completes fewer connections than the default.

**Done when.** A PC record states the gain and the time it costs, and the held-out corpus is run once under item 134's protocol. Its variants are existing measured options only: it tunes no single parameter, which stays ruled out.

### 136. KiCad 11.0.0 release-candidate readiness matrix

**Status:** open

**Added 2026-12-20 (`ai-pcb-layout-boards` research).** Include `(version 20261031)` (KiCad `10.99` nightly files exported by `Sprocket`, `Backplane` and `Cathode` and converted with `kicad-cli pcb downgrade`) as a named version fixture in the native reader check, and verify pre/post-downgrade pad, drill and net invariants alongside item 186.

**Why.** KiCad published [release candidate 1 of 11.0.0](https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available/); the post says the release follows soon unless testing finds critical issues (read 2026-12-16). Item 18 (`#212`) built the SWIG-free harness and tested it on KiCad 10. Every record and workflow is on `10.0.9`, and six places in five tools still import `pcbnew` on some path (`tools/compare_routes.py`, `tools/connectivity_score.py`, `tools/kicad_roundtrip.py`, `tools/paired_bench.py`, `tools/rule_corpus.py`). [REPORT-05](research/parallel-deep-research-2026-12-16/REPORT-05-kicad-platform-distribution.md) reports, to be confirmed on the candidate: the SWIG module is removed in 11, the board file format has a new version, and 11 adds a headless `kicad-cli api-server`, net chains and microvia stacks.

**Do.**
- Use KiCad `10.0.9` for the reference run on all 29 boards.
- Use a separate installation of the KiCad 11 release candidate only for the comparison.
- Run four things and file one matrix of board by stage by KiCad version: (1) the native reader on copies of the 29 boards saved by the candidate, which must read them or refuse by name and never misread, and must refuse an unknown token or a newer file version; (2) the SWIG-free harness from export to DRC on the 29 boards; (3) the IPC plugin's calls against the candidate; (4) every tool path that still needs `pcbnew`.
- Compare DRC results between the two versions by identity.
- Keep the baselines on `10.0.9` throughout item 136.

**Tests.** A fixture board with an unknown token and one with a newer version number: both refused with a message that names the cause.

**Done when.** The matrix is filed under `bench/sweeps/`, each failure is an issue or a line in item 89 or 92, and a CI job on KiCad 11 is proposed for when its packages exist. Item 162 follows.

### 137. Signed and attested distribution: KiCad PCM package, Windows signing, macOS notarisation, SBOM and provenance

**Status:** open

**Why.** The release workflow builds zip files. No workflow signs a binary, notarises one, or writes a bill of materials or a provenance attestation (searched `.github/workflows/`). [REPORT-05](research/parallel-deep-research-2026-12-16/REPORT-05-kicad-platform-distribution.md) reports what a user meets otherwise: a SmartScreen warning on Windows, a Gatekeeper refusal on macOS, and no entry in KiCad's Plugin and Content Manager, whose package format has a field for IPC plugins.

**Do.**
- Build a PCM package of the IPC plugin with the router for each platform, checked in CI against the PCM schema.
- Write an SBOM and a build-provenance attestation for every release artefact.
- Add Windows signing and macOS notarisation steps that run only when the signing identity is present as a repository secret. Without it the release notes say "unsigned". An agent never asks for or handles the secret.
- Document installation from the package.

**Lee.** Choosing and paying for the signing identities, and submitting the package to KiCad's repository, are his: both are publishing.

**Done when.** A release dry run produces a package that passes the schema check with its SBOM and attestation, signed where the secrets exist. Nothing is published by an agent. It follows item 20 (there is a release to package) and item 7 (the plugin is proven in KiCad's window).

### 138. Route-quality report beyond completion

**Status:** open

**Why.** The gates measure completion, new violations, vias, length and time. Items 99 (clearance margin), 112 (designer-parity survey) and 120 (detour outliers) add three views. [REPORT-07](research/parallel-deep-research-2026-12-16/REPORT-07-route-quality.md) lists fifteen measures; those that no item covers are bends and acute corners per connection, segments and jogs, length against a layer's preferred direction, the regularity of vias, whether a bus's members keep their order and spacing, and the uncoupled length of a pair. There is no human baseline for any of them here, so what a designer would change first is not known.

**Do.**
- Add a `quality` block to `--report`, computed from the final routes: per board and per net class, bends per connection, right-angle and acute corner counts, segments per connection, jogs, wrong-way share, the distribution of vias per connection, a bus coherence score and pair-uncoupled length.
- Keep the block in `tools/bench_history.py`, and have `tools/compare_routes.py` print it beside the same measures for the designer's own copper, so that item 112's survey gains the columns.

**Tests.** Hand-made routes with known counts. A record without the block still reads. Routes stay byte-identical.

**Done when.** The block is in the next PC records for all 29 boards with the designers' figures beside it.

### 139. Transactional post-route tidy passes with a protected-intent guard

**Status:** open

**Why.** [REPORT-07](research/parallel-deep-research-2026-12-16/REPORT-07-route-quality.md) describes clean-up in the manner of KiCad's interactive router: small local changes, each applied only if it is legal and makes a measure better, and none touching what the designer or an earlier stage fixed on purpose: tuned lengths and meanders, the coupling of a pair, locked or kept copper, teardrops. `src/router_cleanup.cpp` and `src/smooth.cpp` tidy already. What is left to gain is not known until item 138 measures it.

**Do.**
- Build only the passes item 138 shows a gap for, starting with jog removal, removal of a needless pair of vias, and straight pad entry.
- Put each behind the improvement gate and an opt-in switch, in a fixed order, with the exact checker on every changed segment and a guard that refuses any change to protected copper.

**Tests.** For each pass: a route it improves, a tuned net it must leave alone, and a change it must roll back. `1t == Nt`.

**Kill.** A pass that does not improve its measure by at least 10% on at least 20 of the 29 boards, with `0` new DRC, no lost connection and tuned lengths unchanged within tolerance, is not kept.

**Done when.** Each pass is kept with PC records or recorded as not kept.

### 140. Return-via audit at signal layer transitions

**Status:** open

**Added 2026-12-20 (Cathode research, [NOTES.md](research/cathode-2026-12-20/NOTES.md)).** Also audit local ground-return path detours across refilled two-layer and split ground pours: when two return pads or stitching sites are DC-connected only through a long perimeter path around a wide connector (`iox32` `J1`), report a local return-detour finding (`geodesic_copper_length / euclidean_distance` exceeding a configurable ratio) and propose deterministic legal stitching-via coordinates.

**Why.** The reference-plane audit has three findings (`ReferenceSplitKind` in `include/kr/board_audit.hpp`: a plane void, a plane net split, no reference copper), all about a track over one layer. None looks at a via that moves a signal between layers whose reference planes differ, with no stitching via or capacitor nearby for the return current ([REPORT-04](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md), second recommendation).

**Do.**
- Add a `ReferenceTransition` finding to `src/board_audit.cpp` and `src/audit_report.cpp`: for each signal via of the nets in scope, the reference layer and net before and after, and where they differ the distance to the nearest return via or stitching capacitor.
- Make the distance threshold configurable and the finding report-only by default. Where the stackup is not known, report `unknown`, never a pass.

**Tests.** A via between layers that share a reference: no finding. Two ground planes with a stitching via at 0.5 mm: passes at a 1 mm threshold. No return via: a finding with its distance. No stackup: `unknown`.

**Done when.** The counts on all 29 boards are recorded and default routes are unchanged.

### 141. Pin-pair topology and delay constraints (fly-by, T and star)

**Status:** done 2026-12-20

**2026-12-19, draft.** The pipeline plan accepts `pin_constraints`. The runner checks
the final copper and reports `pin_audits`. See [USER_GUIDE.md](USER_GUIDE.md#pin-order-and-delay).
The DSN delay estimate excludes package delay and assumes FR4. On Windows with GCC 16.2.0,
five `[pin_offline]` cases and two existing parser cases passed (342 assertions). They used
supplied copper and did not run the router. Run the `[pin_route]` cases in
`tests/test_pin_constraints.cpp` in the serial router slot. Verify zero new KiCad DRC violations
on the fixtures and compare unconstrained session bytes on all 29 boards against `345e8540`.
These checks and the benchmark records remain open.

**2026-12-19, saved copper.** The [offline replay](../tests/pin_copper_replay.md)
checked four nets in three KiCad 10.0.9 demos. All 22 pin pairs and nine stubs
agreed with an independent walk of the saved tracks and vias. The audit now sums
each arm from the pin to the tap. This fixes a false failure at the inclusive
11.76 mm stub limit on `interf_u` (`/PC-AEN`). Via lengths and FR4 delays are
estimates. The live checks above remain open.

**2026-12-20, live qualification.** In native WSL Ubuntu with `clang++-18` (`Release`,
`-DKR_WERROR=ON`) and KiCad `10.0.9`, all six `[pin_offline]` cases (244 assertions), all
three `[pin_route]` cases (96 assertions for chain, non-natural chain order, four-load
star, tee, limit failures, stage rollback, `copper_connected()`, internal DRC and `1t == 4t`
determinism) and both `[golden]` cases (32 assertions) passed. Five end-to-end KiCad `10.0.9`
constrained boards (`chain_4load`, `chain_zigzag`, `chain_non_natural`, `star_4load`,
`tee_2load`) passed with `0` new DRC violations, `0` open connections and `1t == 4t` session
identity. The saved-copper replay (`tests/pin_copper_replay.py`, updated to check
`pcbnew.Version()`) passed on Ubuntu KiCad `10.0.9`. Unconstrained default routing on
all 29 boards (8 KiCad demos and 21 KRT boards, PC in use, no speed claims) produced
byte-identical `.ses` files and identical expansion counts against `origin/main` (`60414292`).

**Why.** `src/length_match.cpp` matches the lengths of nets and groups, and one board-wide option chooses how every net's pins are joined (`PinOrder`: `prim`, `farthest` or `dsn`). No constraint says, for one net or class, in which order it visits its pins, how long a stub may be, or what delay is allowed from one pin to another; the source has no fly-by. [REPORT-04](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md) ranks these third: memory buses are routed to them. [REPORT-05](research/parallel-deep-research-2026-12-16/REPORT-05-kicad-platform-distribution.md) reports that KiCad 11 adds net chains, which item 136 is to confirm.

**Do.**
- Add to the routing plan, under its schema version, a constraint per net or class: topology (`chain`, `star` or `tee`), the pin order or the hub, the longest stub, and delay windows per pin pair.
- First an audit that reports order violations, stub lengths and pin-pair delays on a routed board with the existing delay model. Then make the decomposition of a constrained net follow the given order in place of the shortest tree.
- Refuse a constraint that contradicts itself, with a message that names it.

**Tests.** A four-load fly-by fixture routed in order with stubs under the limit; a star with its hub; a contradictory constraint refused. Without a constraint all 29 boards route byte-identically.

**Done when.** The audit and the ordered decomposition pass their fixtures at `0` new DRC.

### 142. Coverage ledger for the round's signal-integrity, power and manufacturing checks

**Status:** open

**Why.** [REPORT-04](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md) makes eleven recommendations. Much of the ground is built (item 71's impedance solver and audits, via span and stub metadata, the decoupling audit, a creepage margin in region inference). This review confirmed two gaps, which are items 140 and 141, and did not establish which of the other nine are met in full. Building any of them before knowing would repeat shipped work.

**Do.**
- Write one table: for each of the eleven, the code and the test that meet it, or the gap with a small fixture that shows it.
- Expected gaps, each a hypothesis until its fixture exists: residual stub length computed from the routed via spans and not only declared; creepage on routed copper and not only in placement; parallel-run length and aggressor budgets for single-ended nets; copper density and balance per layer; versioned fabricator capability profiles beyond item 115's profile selection.
- Put each real gap to Lee as a new item or as a line of item 115 or 126. Write no code beyond the fixtures.

**Done when.** The table is merged under `docs/`, every row with a file and line or a failing fixture.

### 143. Independent exact-boundary clearance oracle at ±1 nm

**Status:** open

**Why.** Whether two shapes are too close is decided by `src/geometry.cpp` and by the scalar, AVX2 and AVX-512 exact-copper kernels. They are tested against each other for identical answers, which shows agreement and not correctness, and `#255` had to fix a 1 nm rounded-rectangle case that KiCad `10.0.9` exposed. [REPORT-08](research/parallel-deep-research-2026-12-16/REPORT-08-verification-testing.md) recommends an oracle written apart from the production code, in exact integer or rational arithmetic, asked at the boundary itself.

**Do.**
- Write a slow oracle for tests only (squared distances in 128-bit integers or rationals, no floating point).
- Generate boundary cases for each pair of shapes (circle, capsule, polygon, rounded rectangle, arc chords) at the clearance minus 1 nm, at it and plus 1 nm, at right angles, at 45° and at rotations in the 0.1° steps KiCad stores.
- Compare the production kernels' answers with the oracle's, and state the boundary policy (is touching a violation) in one place. Item 97's `segments_intersect` symmetry and `dist_point_segment` overflow guard are checked by the same generator.

**Tests.** The oracle agrees with hand-computed cases. A deliberately wrong kernel is caught.

**Done when.** The generator runs in CI, including the sanitizer job, and every disagreement is fixed or written down as policy with a test. A fix that changes a route goes through the gates like any other.

### 144. Cross-machine route-identity matrix with a first-differing-stage report

**Status:** open

**Updated 2026-12-17.** The [ordering checks](research/tool-trawl-2026-12-17/README.md) found that `comp_rep` iteration reaches `snap.airlines` in both live-view paths. An isolated replay of the final path changed the JSON order when only the hash bucket layout changed. The same lines remained present. No change to routed copper or SES was shown. Sort these records by stable net and endpoint keys. Preserve the rule in `include/kr/dru_rules.hpp` at report boundaries too.

**Why.** CI's determinism step compares repeated runs and thread counts on one runner (`tools/determinism.py`). Whether the Linux, Windows and macOS builds write the same session for the same board is checked nowhere. Search costs are floating-point and the standard libraries differ, so a tie may break differently: that is a hypothesis, and one comparison on the PC (PR `#126`) found identical sessions between two compilers. [REPORT-08](research/parallel-deep-research-2026-12-16/REPORT-08-verification-testing.md), fourth recommendation.

**Do.**
- Add a report field of per-stage hashes (after escape, each negotiation pass, clean-up, endgame), off by default.
- Use a test-only salted hash build with two salts on the same inputs. Compare sessions and semantic diagnostics separately, including live airlines, refusal codes, finding sets, chosen objects and coordinates. Exclude explicitly volatile data such as elapsed time. Canonicalize before fuzzy grouping or selecting a witness. Item 114 separately measures route sensitivity to a changed DSN order.
- Have the three `build-test` jobs route the small gate boards and upload the session hash and the stage hashes; a compare job prints, per board, the first stage that differs between two machines.
- Start as a report, not a required check.

**Tests.** The compare tool on two hash files that differ at a known stage names that stage.
Include a multi-island net, two equally severe findings and three values with overlapping pairwise tolerances. A deliberately order-sensitive reducer must fail. Verify both intermediate and final viewer snapshots.

**Done when.** The matrix runs on `main` and the first differing stage or agreement is reported for all three platforms and both salts. Sessions and stable diagnostic fields must match under both salts. Making it a required check is Lee's decision.

### 145. Structure-aware fuzzing of the native `.kicad_pcb` reader with semantic assertions

**Status:** open

**Why.** `fuzz/` holds one harness, `fuzz_dsn.cpp`, for the DSN reader. The native board reader and writer (items 56 and 65) have none. [REPORT-08](research/parallel-deep-research-2026-12-16/REPORT-08-verification-testing.md) recommends mutating the tree of the file and not its bytes, and asserting meaning and not only the absence of a crash.

**Do.**
- Add `fuzz/fuzz_kicad_pcb.cpp` with a mutator over the s-expression tree, seeds trimmed from the 29 boards and the held-out corpus, and a dictionary of KiCad's tokens.
- Assert: reading, writing and reading again gives the same model; no pad moves; a refusal names its token; no crash, no hang and bounded memory.
- Run it in item 88's budgeted CI job and keep regressions under `fuzz/regressions/`.
- Record inputs attempted, successful parse/write/re-read checks, expected refusals, invariant failures, crashes and skipped seeds. A missing corpus, zero successful readbacks or any mismatch fails the job even when the driver exits zero.

**Tests.** Each assertion has a seed that a deliberately broken reader fails.

**Done when.** The harness runs in CI under item 88's budget, and one long run on a cloud machine or the PC has every finding fixed or filed.

### 146. Static analysis, hardened standard library and targeted mutation testing in CI

**Status:** open

**Why.** CI builds with the address, undefined-behaviour and thread sanitizers and measures coverage. It runs no static analyser, no build with the standard library's hardening checks, and no mutation testing (searched `.github/workflows/`). [REPORT-08](research/parallel-deep-research-2026-12-16/REPORT-08-verification-testing.md), ninth and tenth recommendations. Coverage says a line ran; a surviving mutant says no test would notice if it were wrong.

**Do.**
- Add a CodeQL workflow for C++ and Python, as a report at first.
- Add `clang-tidy` with a small checked-in profile on changed files.
- Add one test job built with the standard library's assertions on.
- Add mutation testing limited to `src/geometry.cpp`, `src/verify.cpp` and the exact-copper kernels, run weekly or by hand; turn each surviving mutant into a test or list it as equivalent.

**Done when.** The four jobs run on `main`, their first findings are fixed, filed or suppressed with a reason, and the CI time they add is stated. None becomes a required check unless Lee adds it. They add tools to CI and no dependency to the build.

### 147. Fabrication-output connectivity check: Gerber and drill against the IPC-D-356 netlist

**Status:** open

**Added 2026-12-20 (`ai-pcb-layout-boards` research).** Item 190 extends this check with width-eroded connectivity (rejecting nets joined only by a copper sliver narrower than `min_track_width`), five synthetic Gerber/drill fault mutations, and an optional independent `gerbonara` rendered-area cross-check.

**Why.** Our verdict rests on KiCad's DRC and on our verifier, and both read the board file. Nothing checks the files a fabricator receives. [REPORT-08](research/parallel-deep-research-2026-12-16/REPORT-08-verification-testing.md) recommends rebuilding connectivity from the plotted copper and the drill file and comparing it with the netlist. Item 107 brings the IPC-D-356 pad oracle and item 108 the ledger of disagreements between checkers.

**Do.**
- Add `tools/fab_output_check.py`. Plot a routed board with `kicad-cli`. Use item 167 to reconstruct physical islands from Gerber and plated drills before loading item 107's IPC-D-356 export. Compare pad groups and report opens and shorts. Never use the expected net names to join components.
- Where a second checker is installed (KLayout or pcb-rnd), record its verdict on the same files as a second opinion.

**Tests.** A two-net fixture with a deliberate short in the Gerber and one with a missing drill hit: both found.
Sever an annulus, shift drill registration and mislabel an island while leaving its geometry unchanged. Report each discrepancy without repairing it from the expected netlist.

**Done when.** On the 29 routed boards the check agrees with KiCad's DRC on opens and shorts, or each disagreement is a row of item 108's ledger.

### 148. Per-phase peak-memory and endgame retry telemetry in the report

**Status:** open

**PR review (2026-12-17).** Keep #63’s `pool_tasks`, `pool_stolen`, `worker_busy_seconds` and `conflict_nets` when `tools/bench_history.py` condenses each phase from `src/cli.cpp`. Test zero and absent fields separately. Exclude scheduling and timing fields from route identity. Measure the corridor profile separately in 180.

**Why.** The report gives time and expansions per phase and no memory: nothing in `src/` reads the process's peak working set. The memory budgets in use (the 2 GiB scratch cap, 123 to 141 MiB per worker of coarse heuristic tables in item 95) are computed, not measured. [REPORT-10](research/parallel-deep-research-2026-12-16/REPORT-10-very-large-boards.md) puts measurement first: peak memory per phase, bytes per structure, and how often the endgame tries one connection again.

**Do.**
- Sample the process's peak working set at each phase boundary into `PhaseProfile` (Windows, Linux and macOS each have a call for it).
- Add the sizes of the grid arrays, heuristics, scratch and overlays, and a histogram of attempts per connection in the endgame, the second chance and repair.
- Add fields only, as the lanes rule for the report says, and keep them in `tools/bench_history.py`. No route changes; the cost is under 0.1% of run time.

**Tests.** The fields are present and plausible on a small board (the peak is at least the grid's size). Routes are byte-identical.

**Done when.** The fields are in the next PC records for the 29 boards and for tiled `video` at `4×` and `16×`, so that items 95, 123 and 149 fit and decide on measured numbers.

### 149. Versioned dirty queue with bounded attempts for endgame and repair

**Status:** open

**Why.** Step S14 (PR `#205`) found 60.8% to 70.6% of router time on tiled `video` in the serial endgame and second chance. Item 81 has since merged parallel endgame waves that no switch turns on, so today's share is not known: item 148 measures it. [REPORT-10](research/parallel-deep-research-2026-12-16/REPORT-10-very-large-boards.md) points to queue-based rip-up and re-route with bounded attempts in a detailed router for chips, which reports a third less run time; that figure is not ours. The hypothesis here: the endgame tries a connection again although nothing near it has changed since it last failed. Item 148's histogram tests it.

**Do.**
- Only if item 148 shows at least 20% of endgame expansions spent on such repeats: keep a version number per region of the board, raised by every commit in it; queue a failed connection again only when a region its last search touched has a newer version; bound the attempts per connection; order the queue independently of the thread count.

**Tests.** A fixture where a connection fails twice with nothing changed is searched once. `1t == Nt`.

**Kill.** Under 20% in item 148's measurement: close with the number. Otherwise the result must complete at least as many connections on every board with `0` new DRC and save at least 10% of endgame time on `video` under Step M2; if not, it is not kept.

**Done when.** Kept with PC records, or recorded as not kept.

### Phase V: added on 2026-12-16 (night): the FYTA and Sculta trawl (items 150 to 161)

Twelve items (**150 to 161**) from reading two tools Lee named on 2026-12-16, each read against
`main` (`d59a3ce9`) and items `1`–`149` before it was written down. FYTA (`anarthrous-eda/FYTA` at
`dc904df9`, `AGPL-3.0-or-later`) is a thermal analyser for circuit boards: items **150 to 157** are
what it has that the solver of item 45 and the placement of items 48 and 49 lack. Sculta
(`wrong-nebula/sculta` at `bdf85539`, `GPL-3.0-or-later`; `wrong-nebula/forma` redirects to it) is a
3D modelling engine with nothing about circuit boards in it: items **158 to 161** are practices of its
own engineering. The two notes, [FYTA.md](research/tool-trawl-2026-12-16/FYTA.md) and [SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md), record the first review's findings, source
locations and recommendations. The first review ran neither tool. Their figures are their own,
and each item writes its own code and its own fixtures. Decision 39 holds for every thermal item: a
temperature is a simulation with its assumptions, the pessimistic surface loss stays the default, and
no result is stated as a pass against a part's rated limit.

### 150. Thermal verification cases, independent trace comparison and routed-demo resources

**Status:** open

**Why.** Decision 39 calls for closed-form cases, refinement and an independent solver. The matched trace comparison requested in item 45 is still outstanding. `tests/test_thermal_dc.cpp` holds seven test cases (closed forms, a fixed point, a refinement study, a min-cut check and determinism), and none compares the solver with another program's answer. FYTA publishes two cases with their answers that the present solver can be run against today ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), rows 4 and 19): a two-layer plate that two separate programs solve to within 0.04% of each other, and a small source on a thick disc with an exact answer, on which FYTA's own one-step model reads 15% low. HyperRoute couples adjacent copper layers in one step too (`src/thermal_dc.cpp:1507-1514`), so the same error is likely here, and it is not measured.

**Do.**
- Add the two-layer plate as a test: a 60 mm square, two 35 µm copper layers on 1.5 mm FR-4 (`k_xy` 0.81, `k_z` 0.29), `h = 10 W/(m²·K)` on each face, 1 W into a 5 mm patch in the middle of the top layer. The published answers are top peak 34.14 K, top mean 14.2390 K and bottom peak 18.20 K. The two means follow from the energy balance alone (top 14.239 K and bottom 13.539 K, from `hA` = 0.036 W/K and a laminate conductance `k_z A / t` of 0.696 W/K), so they must hold at every cell size: assert them. The peaks are what the comparison tests: report their difference from the published ones at cells of 1.0, 0.5 and 0.25 mm.
- Add the thick-laminate case: 1 W into a source of 1 mm radius on the top of an isotropic disc of radius 20 mm and thickness 1.6 mm, with the remaining top and rim adiabatic. Use a conductivity of `k = 1 W/(m·K)`, with `h = 10` below. Compute the exact answer in the test from the series solution for a source on a finite disc with a film coefficient, and check that it gives the published 427.2 K mean rise over the source at the top surface before relying on it.
- Write the measured differences of today's solver, with the cell sizes, beside the solver's stated assumptions in the documentation.
- Complete item 45's independent check. Try FieldCraft first on a uniform copper trace over a substrate. If it cannot reproduce the boundary conditions, document why and use another independent open solver. Apply the same fixed, uniform `I²R` once in both models. Match geometry, materials, ambient, loss boundaries and probe locations. Record solver revisions, inputs, commands, meshes, energy balances, rise profiles and the largest absolute and relative differences after refinement. Define how near-zero reference rises are handled before comparison. Explain every difference above 5%.
- Also file item 45's routed-demo cell count, peak memory and time on Lee's PC with synthetic currents clearly labelled. Keep the external comparison apart from hardware validation in 155.

**Tests.** The two cases. The energy balance holds to the solver's tolerance. A deliberately wrong dielectric conductance is caught by the plate's bottom peak.

**Done when.** The plate and disc run in CI. File the matched trace comparison, explanations and demo record with replay instructions. Item 151 uses only the plate and disc errors for its 5% decision.

### 151. Sub-layers through thick dielectric in the thermal solver

**Status:** open

**Why.** One coupling step per dielectric treats the laminate between two copper layers as a single resistance, which cannot hold heat that spreads sideways inside the laminate under a small source. FYTA measured its own one-step model 15.0% low on such a source, and 18.6% to 29.5% low at a pad's centre on a 2-layer FR-4 board, and cuts laminate thicker than 0.4 mm into up to three hidden sheets, which brings the first case to 3.3% low ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 4). An error on the low side is the wrong side for decision 39, which asks for pessimism.

**Do.**
- Add optional conducting sub-layers inside a dielectric thicker than a stated thickness in `src/thermal_dc.cpp`, each with the laminate's in-plane conductivity, so that unknowns are added only where the laminate is thick.
- Keep the present model as the default until item 150's cases show the gain on this solver. Then decide the default in the same pull request, with the placements of item 49's gate boards compared before and after.

**Tests.** Item 150's thick-laminate case moves towards the exact answer as sub-layers are added, never away from it. With no sub-layers the result is bit-identical to today's. `1t == Nt`.

**Kill.** If item 150 measures the one-step error of this solver at under 5% on both the plate and disc, close this item with that number.

**Done when.** The error with and without sub-layers is in the solver's assumptions report, and the default is decided on that evidence.

### 152. Junction and case nodes from θJC and θJB, with heat entering through the pads

**Status:** open

**Why.** The solver spreads a part's power as a uniform flux over its footprint box (`src/thermal_dc.cpp:1587-1618`), and the placement term adds `power × θJA` afterwards (`src/thermal_placement.cpp:1148-1149`). θJA describes the part alone on a JEDEC test board and says nothing about the copper under it on this board. The part data of item 43 already holds `theta_jc_c_per_w` and `theta_jb_c_per_w` (`include/kr/part_data.hpp:198-199`), and neither the solver, the placement nor the loop reads them. FYTA uses the two-resistor model those fields are for: a junction node joined to the board under the pads through θJB and to the case through θJC, with an exposed pad taking the heat straight into its copper ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 8).

**Do.**
- When a part has θJB, add a junction node and a case node to the solve: the junction joins the copper cells under the part's pads through θJB, shared between the pads by area, and joins the case through θJC; the case loses heat to the air from the part's top face. Mark an exposed pad from the footprint and take its heat through it.
- Fall back to today's footprint flux when the fields are missing, and say in the report which model each part used.
- Report the junction rise per part and, when the part data has a junction limit, the share of the margin used, as a number. No pass or fail wording (decision 39).

**Tests.** A single part on a uniform board with every other loss path closed: the junction rise is `P × θJB` above the mean of the cells under its pads, to the solver's tolerance. A part without θJB reproduces today's result bit for bit. The heat entering the board equals the part's power less what leaves through the case. `1t == Nt`.

**Done when.** The junction model is used wherever the data exists, the report says which parts fell back, and the placements on item 49's gate boards are compared before and after.

### 153. Surface loss that depends on temperature: natural convection by orientation, and radiation

**Status:** open

**Why.** The solver takes one fixed film coefficient per face, 10 W/(m²·K) by default (`include/kr/thermal_dc.hpp:79-81`). The loss from a real board grows with its temperature and depends on which way the board faces, and radiation alone is 6.44 W/(m²·K) at 60 °C into 25 °C for an emissivity of 0.9. So one number cannot tell a vertical board from a horizontal one or a hot board from a cool one, and how pessimistic 10 is depends on the rise. FYTA evaluates the published correlations at each face's temperature, adds linearised radiation, and repeats until the temperatures stop moving ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 6).

**Do.**
- Add an opt-in surface model to `thermal_dc`: the Churchill–Chu correlation for a vertical face, the horizontal-plate correlations for a face up and a face down, and radiation with a stated emissivity, evaluated at each face's temperature and repeated to a fixed tolerance under a fixed cap on the number of rounds, so that the result is deterministic.
- Take the board's orientation as an input with a stated default. Today's fixed coefficient stays the default model.
- Report the coefficients the rounds ended on, beside the assumptions the solver already lists.

**Tests.** A 100 mm vertical isothermal plate losing 2 W rises 10.07 K: the test solves the same scalar equation on its own and compares. The radiative coefficient at 60 °C into 25 °C with emissivity 0.9 is 6.44 W/(m²·K). The rounds reach the same answer from two different starting temperatures. Default output is bit-identical.

**Done when.** The option passes those tests, and its difference from the fixed default is reported for item 49's gate boards, so that Lee can decide whether the default should change.

### 154. Forced air: flow speed and direction, and air warmed by the parts upstream

**Status:** open

**Why.** The loop knows one airflow, `still_air_natural_convection` (`include/kr/place_route_loop.hpp:224`). A board cooled by a fan is placed differently: a part downstream of a hot one sits in warmed air, which gives the placer an ordering along the flow that still air does not have. FYTA models it with the flat-plate correlation, a flow angle and the warming of the air along its path ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 7).

**Do.**
- Add a flow speed and a direction to the surface model of item 153: the laminar flat-plate coefficient `Nu = 0.664 Re^½ Pr^⅓` from the leading edge, and an air temperature that rises along the flow by the heat picked up upstream.
- Give `thermal_placement` the same term, so that the order of hot parts along the flow is scored.
- State the limits in the report: laminar flow over a flat board, and no wake behind a tall part.

**Tests.** The average coefficient over a plate matches the closed form. The heat the leaving air carries equals the heat convected, to the solver's tolerance. Of two equal parts in line the downstream one is hotter, and reversing the flow swaps them. Zero speed reproduces item 153 bit for bit.

**Kill.** No board in the corpus states an airflow. Take this item when a board cooled by a fan is in hand or Lee asks for it; until then it stays open and unstarted.

**Done when.** The option passes those tests and the placement of a fan-cooled board is shown with and without it.

### 155. Thermal validation against published measured boards and JEDEC package boards

**Status:** open

**Why.** Decision 39 says the solver is verified and not validated, because Lee had no measured board, and it names what would change that: a measured board appears, item 45 gains a validation step and its report says which board. FYTA rebuilds boards from published experiments and prints the measured values beside them ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 19): a 3 W PQFP-160 on the SEMI G42-88 test board, measured in still air and at 1, 2 and 4 m/s (Lohan and Davies, in V. Eveloy's thesis, Dublin City University, 2003); fifteen PQFPs on one board from the same thesis; a vented eight-board module (Beckermann et al., 1994); and sixteen packages on JEDEC boards against their data-sheet θJA. Lee said on 2026-12-16 that a published measurement of somebody else's board serves decision 39.

**Do.**
- Lee answered on 2026-12-16: published measured boards count (decision 39, updated). What the report may say stays as that decision has it: the boards and the differences are named, and no temperature is stated as a pass.
- Read the primary sources, not FYTA's account of them. Rebuild each board as a fixture of this repository from the source's own drawing and table, with the source, the page and everything that had to be assumed recorded beside it, under `AGENTS.md`'s corpus rules.
- Run the solver with items 152 and 153 on, report the difference from each measured value, and list every input that was fitted. A value that a model input was fitted to is not a validation point: FYTA set the PQFP's θJB from the still-air measurement, so that point proves nothing there, and the same rule holds here.
- The cases with moving air wait for item 154.
- Compare the JEDEC package boards with the data-sheet θJA as a plausibility check only: FYTA's own note is that those figures are themselves simulations.

**Tests.** The fixtures load and their provenance records are complete. The comparison runs in CI and fails when a difference moves by more than a stated amount from the recorded one, so that a later change to the solver shows. It does not assert agreement with the measurement.
Record signed local errors, worst probe, aggregate error, resolution and termination reason per run. Hold calibration cases out of the score. A finer grid or a small board-average error cannot qualify a failed or oscillating run.

**Done when.** Item 45's report says which boards the solver was compared with and by how much it differed, decision 39's row names the boards, and no temperature is stated as a pass.

### 156. Where each part's heat goes, and thermal what-if edits

**Status:** open

**Why.** The solver's report gives totals for the board (`include/kr/thermal_dc.hpp:324-329`). It does not say how a hot part's heat leaves: through vias to the other side, sideways along the copper, through the laminate, or from the face above it. That split tells a designer whether more vias or more copper would help. FYTA reports it per part and solves named edits (a via array under a part, a layer made solid copper, another copper weight) to compare them part by part ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), rows 15 and 16). Item 121's what-if routes without optional parts and does not cover this.

**Do.**
- Add heat-path shares per part to `ThermalDcReport`: the power leaving the cells under the part by each path, summed from the solved field.
- Add a list of edits to the solver call of `place_route_loop`: thermal vias under a named part, a named layer filled with copper inside a rectangle, a copper weight. Solve each and report the change in every part's rise against the unedited board. An edit changes no board file.
- Reuse geometry only while geometry, stack, contacts and relevant boundary data remain valid. A load edit must refresh the right-hand side and temperature-dependent coefficients. Check fresh residuals and heat balance, retry cold on failure, and verify warm and cold results against the same tolerances. Include stale-result and cancellation tests.

**Tests.** The shares of each part sum to its power, to the solver's tolerance. `N` added barrels under a part raise the conductance between the two layers there by `N` times one barrel's. An empty list of edits is bit-identical to today.

**Done when.** The report carries the shares and the what-if table on item 49's gate boards, and the user guide shows how to ask for an edit.

### 157. A local data-sheet folder as a part-data source

**Status:** open

**Why.** Part data comes from two online services (`tools/part_data_fetch.py`: pcbparts.dev and Zenode) and a cache. A part that neither service knows, or a run with no network, has only what is already cached. FYTA reads a folder of data sheets the user already has: it matches a PDF to a part by its part number, reads the thermal table, picks the column by package and pin count, and keeps the text it took each value from ([FYTA.md](research/tool-trawl-2026-12-16/FYTA.md), row 13).

**Do.**
- Add a third source to `tools/part_data_fetch.py` that makes no network call: a folder of PDFs matched by manufacturer part number, giving θJA, θJC, θJB and the junction limit, with the file, the page and the source text stored as the value's citation.
- Mark every value from it with its source. When it disagrees with a value already cached from another source, report the two and overwrite nothing.
- Reading text from a PDF needs a library. Name it in the pull request and import it only when this source is used, so that the tool runs without it and says what is missing.

**Tests.** Two synthetic data sheets with known tables, one with a column per package: the right column is read, and a sheet with no thermal table yields nothing, not a guess. The audit gate of item 43 (at most 2 mismatches in 50, and no typical value taken as a maximum) still passes.

**Done when.** A run with `--offline` and a data-sheet folder fills the thermal fields of parts the cache lacks, each with its citation.

### 158. Drill depth-to-diameter and outline inside-corner radius in the fabrication audit

**Status:** open

**Added 2026-12-20 (`ai-pcb-layout-boards` research).** Item 190 adds component-PTH versus via versus NPTH hole-wall clearance separation and separates hard capability failures from small-via and filled/capped via-in-pad surcharge flags.

**Why.** The drill audit checks a minimum and a maximum diameter (`include/kr/teardrops.hpp:185-188`). A fabricator also limits how deep a hole may be for its width, because plating thins in a deep narrow barrel, and how sharp an inside corner of the outline or of a slot may be, because a round bit cuts it. The board's thickness is read (`include/kr/kicad_pcb.hpp:110`) and no check uses it. Sculta makes the two matching checks for machined parts, `bore_depth_ratio` and `internal_corner_radius` ([SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md)).

**Do.**
- Add a drill aspect-ratio finding to the fabrication drill audit: the hole's depth (the board's thickness for a through hole, the span from `include/kr/via_spans.hpp` for a blind or buried via) over its finished diameter, against a limit.
- Add an outline finding to `src/board_audit.cpp`: each concave corner of the outline and of every cut-out and slot, with its radius against a minimum.
- Take both limits from options, with defaults stated as assumptions, and from the fabricator profile when item 115 provides one. Neither limit is taken from Sculta: its numbers are for milling metal.

**Tests.** One fixture per finding, with the measured value and the limit asserted exactly: a 0.2 mm hole through 1.6 mm (ratio 8), a blind via, a square inside corner, and a rounded one that passes. A board with no stackup reports the depth check as not run, not as passed (item 126's rule).

**Done when.** Both findings are in the audit report and in the HTML report with their values, and the 29 boards are listed with their worst ratio and corner.

### 159. Finding-code reference in the user guide, checked against the source

**Status:** open

**Why.** `tools/check_options.py` keeps every command-line option in the usage text and in `README.md`. Nothing does the same for the names the audits report: `orphan_stub`, `acute_acid_trap`, `plane_void` and the others (`src/board_audit.cpp:44-55`) are in no file under `docs` nor in `README.md`, so a user who meets one in a report has only the source to say what it means. Sculta tests that every code its source can emit has a row in its reference, and that every row is a real code ([SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md)).

**Do.**
- Add a table of every finding and refusal name to `docs/USER_GUIDE.md`: the name, what it means, what was measured, and what usually fixes it.
- Add `tools/check_findings.py` in the manner of `tools/check_options.py`: it collects the names from the `*_kind_name` functions in `src` and fails when a name has no row or a row has no name. Run it in the CI job that runs `check_options.py`.

**Tests.** A name added to a fixture source without a row fails. A row without a name fails. The real tree passes.

**Done when.** Every name that an audit, pre-flight or verifier report can carry has a row, and CI keeps the two in step. Item 104's refusal codes join the same table when they exist.

### 160. One-line errors with the nearest name for an unknown option or plan key

**Status:** open

**Why.** An unknown option prints `error: unknown option` and then the whole usage text (`src/cli.cpp:2076`), about 250 lines, so the error itself scrolls away. The router has 121 options. Sculta answers with one line, the nearest valid name when exactly one is close, and where to find help ([SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md)).

**Do.**
- On an unknown option, print one line: the option, the nearest option name when exactly one is within a small edit distance, and "see --help". The exit code stays 64, and the usage text is printed only for `--help`.
- Do the same for an unknown key in a routing plan (`src/routing_plan.cpp`) and in a floorplan (`src/placer.cpp`).
- Compute the suggestion by a fixed rule with fixed tie-breaking, so that the message is the same on every machine.

**Tests.** A one-letter typo suggests the option. A name close to two options suggests neither. An unrelated word suggests nothing. The exit code stays 64. `--help` is unchanged.

**Done when.** The three readers answer in one line, and `tools/check_options.py` and the option tests still pass.

### 161. CI guard against user-home paths in tracked files

**Status:** open

**Why.** Nineteen tracked files outside `bench/corpus` hold a path under a user's home folder: scripts under `bench/sweeps/` that run only on the machine they were written on (`bench/sweeps/2026-11-28_gcc-vs-clang/build.cmd`), and recorded `source_path` values in evidence files (`bench/sweeps/2026-12-13_d4-meander-validation/validation.json`). They publish a user name and a folder layout, and a script with such a path does not replay on another machine. Sculta fails its CI on such a path, with a list of allowed exceptions ([SCULTA.md](research/tool-trawl-2026-12-16/SCULTA.md)).

**Do.**
- Add `tools/check_local_paths.py`: it scans tracked text files for home-folder paths as written on Windows, Linux and macOS, and fails on any that is not in an allow-list file with a reason for each entry. The third-party corpus boards are allowed as a folder.
- Fix the scripts to take the path from an argument or from their own location. In recorded evidence, replace the home prefix with a placeholder where the record's meaning does not depend on it, and allow-list the rest.
- Run it in CI beside the other repository checks.

**Tests.** A fixture file with a home path fails. An allow-listed one passes. The corpus passes. The real tree passes after the fixes.

**Done when.** The check runs in CI, and the tracked tree holds no home path outside the allow-list.

### Added on 2026-12-16 (night) by Lee's decision 42: the latest KiCad (item 162)

One item from Lee's answer of 2026-12-16, "I want to adopt the latest version of KiCad when available"
(decision 42). It follows item 136, which tests the release candidate.

### 162. Move to KiCad 11.0.0 when it is released: pins, harness, baselines and records

**Status:** open

**Version requirement (2026-12-17).** Decision 42 now specifies KiCad `10.0.9`. The migration steps below apply only after a change to that decision.

**Why.** All five KiCad workflows use `10.0.9`. The three baseline tables in `tools/ci_regression.py` and the latest `pc` and `krt-boards` records use that version.
A new version can change how KiCad reads a board or which DRC violations it reports. A version change needs its own pull request and benchmark records.

**Do.**
- When `11.0.0` is released and item 136's matrix has no failure left open, add its packages to the package store the workflows install from, and install it on the PC.
- In one pull request: move every workflow's pin; run the 29 boards through the harness on `11.0.0`; update `BASELINES`, `FULL_BASELINES` and `PLANNER_BASELINES` from that run; file new `pc` and `krt-boards` records made on `11.0.0`; and change the version named in `AGENTS.md`, `README.md`, `STATUS.md` and `docs/BENCHMARKS.md` (`git grep` for `10.0.9` and for `KiCad 10` finds the rest, in comments and tests).
- Compare DRC between `10.0.9` and `11.0.0` by identity for every board, and explain each board whose routed count or DRC result moves. A move the new version causes is reported as that, not tuned away.
- Keep reading boards saved by KiCad 10: the native reader has to accept both file versions.
- For each future version change, use a separate pull request that refers to decision 42.

**Tests.** The gates of `AGENTS.md` on `11.0.0`, all green at the pull request's commit: 0 new DRC on the 29 boards, `1t == Nt`, the regression gate, the full gate, the planner gate and the incremental gate. A board saved by KiCad 10 and the same board saved by KiCad 11 route to the same session, or the difference is explained.

**Done when.** `main` is gated on KiCad `11.0.0`, the records of both suites are on it, and no workflow or document names `10.0.9` as the current version.

### Phase W (2026-12-17). Footprint power, board readers and evidence for review

Lee requested the input features in decision 43. The [second review](research/tool-trawl-2026-12-17/README.md)
gives the source revisions, evidence and limits. The field names, precedence and supported subsets
below are implementation proposals. Each reader gets a documented version matrix, bounded parsing,
a redistributable positive fixture that runs in CI without a vendor installation, a negative fixture
and diagnostics naming the source object. Write original code and tests. Check the licence of any
decoder, including its dependencies and data, before adopting it. Never modify the source design.

### 163. Read operating dissipation from footprint fields

**Status:** open

**Why.** `src/placement_io.cpp` collects properties but repeated keys collapse into a map.
`merge_part_thermal_specs` in `src/place_route_loop.cpp` takes the larger positive cached rating
and inferred maximum, then applies caller specifications. An assembly can use the same resistor
twice and dissipate different power in each position. The part's rating cannot tell us either load.

**Do.**
- Read an optional `PowerDissipation` on the placed instance, with `FYTA_POWER` as a compatibility
  alias. Document the exact spellings. Parse finite non-negative decimal values with W, mW or µW
  (also uW) in a locale-independent way. Accept plain watts for the FYTA alias and say so in the
  report. Ignore generic `Power`, catalogue ratings and part values as field names for dissipation.
- Validate occurrences before flattening to a map. Report the reference, field, original text,
  units, normalized watts and source. Refuse malformed, negative, overflowing, non-finite or
  conflicting declarations. Coalesce equivalent repeats. Distinguish zero, absent and invalid.
- Use a named case override first, then a caller override, then the footprint value, then the existing
  no-field calculation. Show the winning and displaced sources. Keep the rating separate and
  identify the legacy fallback when it uses a maximum. Never add these alternatives together.
  Exclude unfitted parts from device heat while retaining their board copper and its Joule loss.
- Pass one resolved value to region inference, thermal placement and the routed-board solve.
  Keep an explicit zero distinguishable from missing data through the positive-only filters. Use the same resolver in item 117's
  named cases and in the foreign readers as they land. No lookup is needed to decode a field.

**Tests.** Track two fitted references with one part number, `500 mW` and `0 W`, through a real
CLI run, the placement term and the final heat budget. Swap the population, override to zero,
try equal and conflicting aliases, a rating alone, missing units and malformed inputs. Assert
device watts, copper loss and total heat separately. With no field, reproduce the previous
session and thermal results. Check one and several threads.

**Done when.** A board alone supplies per-instance heat without a side file or network request.
The report explains each chosen value and each omission. The examples round-trip unchanged through
KiCad I/O and all temperatures carry decision 39's simulation label.

### 164. A common board input contract and routing eligibility checks

**Status:** done 2026-12-20

[PR #334](https://github.com/lfarrand/hyperroute/pull/334) adds the versioned
[board input model and eligibility API](ARCHITECTURE.md#board-input-checks-item-164)
in `include/kr/input_facts.hpp`, `include/kr/board_input.hpp` and `src/board_input.cpp`.
`read_dsn_input` and `read_kicad_input` keep source SHA-256 hashes, units, precision,
coordinate frames, source records, supplements and canonical `reference_pads()`.
`eligibility` checks inspection, connectivity, thermal analysis and routing separately with
stable refusal codes shared with item 104, and `src/cli.cpp` and `require_routing_input`
stop unsafe imported boards before direct or planned routing or copper output. Unit tests
check DSN/SES parity, all 21 KRT boards and eight demos through the native adapter,
PolarFire drill limits, Jetson rule-scope limits, `default_smd` non-relaxation, expansion
limits, cyclic references, CLI DSN refusal reports and valid counterexamples.

**Added 2026-12-20 (`ai-pcb-layout-boards` research).** Refuse unrecognized newer `.kicad_pcb` schema headers such as `(version 20261031)` cleanly before routing, and expose canonical input component, pad, courtyard, lock and outline snapshots so item 186 can verify post-layout integrity independently of the working board.

**Why.** Items 56 and 65 preserve KiCad data. DSN cannot carry all the facts used by placement,
plane, via and thermal checks. Requiring another editor to import a board first obscures losses.

**Do.** Feed the existing `kr::Board` and analysis consumers from a shared, versioned input model.
Keep source-specific records beside it for diagnostics. Begin with the existing KiCad and DSN paths
as controls. Preserve source file hashes and object IDs, coordinate frame, units, precision, layer
order, stack materials, contours and holes, padstacks, drill spans and plating, components, fields,
fitted state, nets, rule scope and precedence, locked copper, zones, actual fills and keepouts.
Distinguish absent, unknown, unsupported and explicitly supplied values. Convert geometry once,
check finite ranges and bound file, archive, allocation and primitive counts before expansion.

Give inspection, connectivity checking, thermal analysis and routing separate eligibility results.
State missing facts and any explicit supplements with source and scope. Keep partial imports
readable. Block an affected operation before any output copper if geometry, net identity, spans,
locks or applicable rules are unresolved. Missing thermal material data need only block the analyses
that require it. Reuse item 104's refusal vocabulary when available. No reader may silently relax
a rule, guess units from board size or require KiCad, a vendor program or an online service.

**Tests.** Exercise repeated pad numbers, same coordinates on different layers, holes in pours,
off-board pads, flipped parts, unknown units, a lost lock and a partially supported rule. Shuffle
records and compare canonical facts. Reject extreme coordinates, cyclic references and truncated
containers without partial writes. Verify no change to existing DSN/SES or native KiCad round trips.

**Done when.** A headless fixture passes through model, checks and router without any editor.
Each missing fact disables only the unsafe operations with a stable reason. Items 165–167 can use
one set of reference facts and one eligibility API.

### 165. Read native Altium Designer boards and project variants

**Status:** done 2026-12-20

[PR #351](https://github.com/lfarrand/hyperroute/pull/351) adds the clean-room
[Altium Designer reader](ARCHITECTURE.md#altium-designer-reader-item-165) in
`include/kr/altium_reader.hpp` and `src/altium_reader.cpp`, integrated with
`BoardInput` in `include/kr/board_input.hpp` and `src/board_input.cpp`. The
reader validates MS-CFB headers, FAT, DIFAT, MiniFAT, directory graphs and
`FileHeader` versions before decoding `.PcbDoc` streams. It applies Altium
units, origin, rotation and bottom-layer mirroring once, keeps polygon
boundaries separate from actual poured copper and voids, evaluates
priority-ordered rules fail-closed, confines `.PrjPcb` paths inside the project
root, rejects ambiguous multi-board projects, and applies variant fitted and
alternate-part overrides. Unit tests in `tests/test_altium_reader.cpp` verify
reference coordinates, mirrored asymmetric custom pads, two assembly variants,
deterministic headless routing (`1t == 4t`) and refusal diagnostics.

**Do.** Read binary `.PcbDoc` directly. Check compound-file streams and versions before decoding.
Support an optional `.PrjPcb` with explicit board and variant selection, project-relative paths
and no ambiguous first-board choice. Apply units, origin, rotation and mirroring once. Preserve
per-layer pad geometry, holes, stack plies, cutouts, tracks and arcs, split planes, poured areas
and voids, net assignments, clearances, rule priorities, keepouts, locks, component properties
and fitted state. Distinguish a polygon boundary from actual filled copper.

**Tests.** Compare a nonzero-origin board with a mirrored asymmetric custom pad and two variants
against independently checked pad coordinates, nets, rules and populated parts. Test an ambiguous
project, missing stream, invalid length, unsupported rule and a path outside the selected project.

**Done when.** The supported board opens without Altium or KiCad, matches the reference facts
and supplies a routable case. Incomplete cases retain named diagnostics and cannot emit unsafe copper.

### 166. Read native Cadence Allegro boards

**Status:** done 2026-12-20

[PR #352](https://github.com/lfarrand/hyperroute/pull/352) adds the clean-room
[native Cadence Allegro board reader](ARCHITECTURE.md#native-cadence-allegro-board-reader-item-166)
in `include/kr/allegro_reader.hpp` and `src/allegro_reader.cpp`. It decodes
nine documented Allegro database revisions (`0x00130000`–`0x00141800`, LE and
BE), sequences binary X and Y cursor reads explicitly across compilers, refuses
EAGLE XML/binary and Extracta-as-primary inputs from file bytes, preserves
units, axes, full cross-section stacks up to 32 copper layers, per-layer
pads/thermals/antipads, plated and unplated holes and slots,
through/blind/buried/micro via spans, shapes with voids, `FIXED` tracks and
arcs, constraint sets, and component attributes, and blocks routing on missing
outlines or unresolved external `.dcfx` constraint references. Extracta reports
reconcile as separate Item 164 supplements with conflict checks. Catch2 tests
(`tests/test_allegro_reader.cpp`) verify the committed asymmetric 4-layer
binary fixture `tests/fixtures/allegro-multilayer.brd` against
`tests/fixtures/allegro-multilayer.ref.txt` and route it headless (`1t == 4t`
`.ses`, zero verifier errors, untouched `FIXED` copper).

**Do.** Decode native binary `.brd` directly for an explicit list of revisions. Identify the
format from the contents and reject ambiguous inputs, including Eagle boards with that extension.
Treat an Extracta report as a separate optional source. Keep database units and axes, stack order,
layer-specific pads and antipads, plated and unplated holes and slots, via spans, plane clearances,
voids, routed shapes, connectivity, constraints, fixed objects and component attributes.
Report external constraint data the board lacks. Never synthesize a layer stack or truncate layers.

**Tests.** Check an asymmetric multilayer board with blind and buried vias, a slot, a void and
a protected track. Compare against a separately obtained layer, padstack and connectivity listing.
Include an unsupported revision, corrupt object reference, wrong dialect, missing outline and more
layers than a decoder supports. A private fixture or a skipped decoder cannot satisfy the gate.

**Done when.** A native fixture is readable and routable with neither Cadence nor KiCad installed.
Counts, coordinates, spans, rules and omissions are independently accounted for.

### 167. Read Gerber artwork, job files and drill data

**Status:** done 2026-12-20

**2026-12-20, PR #349.** [PR #349](https://github.com/lfarrand/hyperroute/pull/349) adds the
clean-room [Gerber and drill reader](ARCHITECTURE.md#gerber-and-drill-reader-item-167) in
`include/kr/gerber_reader.hpp` and `src/gerber_reader.cpp`. The reader loads RS-274X layers
with X2/X3 attributes, `.gbrjob` or versioned manifest files, and XNC or Excellon drill files
(including `G85` and `M15`/`G01`/`M16` slots, PTH/NPTH plating and blind/buried spans) without
KiCad. A 2D planar arrangement computes surviving dark-minus-clear copper islands, checks
drill and layer registration before joining copper across layers, and reports islands, holes,
connected groups and X2/X3 attribute conflicts. Artwork-only packages stay inspectable while
`eligibility` refuses design connectivity and routing; complete supplemented packages route
cleanly with plotted copper preserved as fixed copper. Unit tests and fixtures in
`tests/test_gerber_reader.cpp` and `tests/fixtures/` verify metric and inch parity, all
refusal cases and deterministic headless routing.

**Do.** Load an ordered set of RS-274X layers with X2/X3 attributes where present. Accept
`.gbrjob` or a versioned explicit manifest for roles, stack and registration. Read XNC and
documented Excellon dialects, including slots, plating and start/end layers. Resolve unit and
zero suppression, aperture definitions and macros, flashes, draws, arcs, regions, step repeats,
transformations and ordered dark/clear operations. Preserve profile cutouts and component and
net attributes. Check all layers and drills use the intended registration before joining copper.

Treat plotted copper as fixed. Report its islands, holes and attribute conflicts even without a
netlist. Never infer an outline from a bounding box, decide a net by majority vote or silently
accept missing drills. Artwork alone permits inspection. To route, require an independently supplied
design netlist, terminal and pad identities, outline, complete layer and hole data, keepouts and
applicable routing rules reconciled under item 164. Item 147 tests the resulting physical connectivity
against independent intended nets without using them to grow, join or relabel islands.

**Tests.** Use a metric job and an equivalent inch set with an arc, nested clear region, macro,
plated slot, unplated hole and partial span. Check the exact surviving copper and connected groups.
Reject ambiguous profiles, duplicate layer roles, missing required drill files, contradictory labels,
wild repeat counts and a shifted drill origin. A no-net artwork set stays inspectable.

**Done when.** Gerber and drill files load without KiCad. The report explains which operations
are available. A complete supplemented case routes and an artwork-only case cannot claim design
connectivity or write a route.

### 168. Cross-format routing and verification without an installed editor

**Status:** open

**Do.** Build a small, licensed equivalent design in each supported format with independently
tabulated expected geometry, connectivity, power and constraints. Include a mirrored footprint,
a cutout, locked copper and a layer transition. Pin file hashes, revisions, precision and a
mapping between source IDs. Give the Gerber set its own declared design supplements. Compare
canonical facts at source resolution, including gaps, effective rules, spans and per-part watts.
Report expected losses by format. Do not treat agreement between two adapters as independent truth.

**Tests.** Run the CLI in CI without KiCad or vendor tools. Verify preserved copper, pad groups,
clearances and rule compliance with independent fixture assertions. Re-read the session against the
same normalized design and check net and layer identity. Test a lost pad, short, swapped layers,
stale supplement and unknown constraint. Repeat after record permutations and at 1 and N threads.
Keep KiCad's 29-board regression checks as a separate control wherever the existing paths change.

**Done when.** Publish the supported versions and feature matrix, repeatable commands, reports and
a verified route per complete input. Accept SES only where the source mapping is lossless. State
what remains inspection-only and which external checks were unavailable. Native Altium and Allegro
writers and a fabrication release are outside this reader task.

### 169. Rated heatsinks and explicit chassis contacts

**Status:** open

**Why.** Several parts can share a heatsink or conduct heat into a housing. Start this item
when a documented assembly with contact data is available. Until then keep it open.

**Do.** Add opt-in case or board contacts with declared overlap, interface resistance or thickness,
conductivity and area. Link to a shared sink or chassis node with a rated resistance curve and
explicit ambient or enclosure condition. Mask covered area and count convection and radiation once.
Flag extrapolation, uncertain geometry, blocked contact and limits of a lumped chassis. Defer
flow-dependent curves to item 154. No STEP recognition or full CFD solver is needed.

**Tests.** Compare a series resistance chain and two sources sharing a sink to independent
heat balances. Test partial coverage, a gap, wrong units, invalid resistance, a curve endpoint
and no contacts. Removing the sink restores the previous model.

**Done when.** The report gives heat by contact, residual, assumptions and simulated rises with
and without a sink. An unconfirmed contact earns no cooling credit.

### 170. Locate each fabrication finding on the board

**Status:** open

**Added 2026-12-20 (Cathode research, [NOTES.md](research/cathode-2026-12-20/NOTES.md)).** Extend the same object-linked JSON and HTML witness format to electrical-intent contracts (power-stage bridges in 192, gate-return loops in 193, Kelvin sense taps in 194, and commutation loops in 196), marking each obligation explicitly as `verified`, `violated`, or `unassessed` (with missing assumptions named) so clean DRC never implies unrun thermal or inductance sign-off.

**Do.** Give item 158's drill and corner findings stable object IDs, layer or span, location,
measurement, limit, units and a reason when unavailable. Link JSON and HTML rows to the same
geometry. Show the selected object on its layer and retain all tied findings in canonical order.
Choose a representative by severity and stable identity. Off-board probes and missing stack data
must show unavailable values. A hidden or dismissed finding still affects eligibility.

**Tests.** Use an off-centre notch, coincident objects on different layers, two equal minima,
a missing stack and a clean board. Check the rendered selection as well as the record. Reorder
objects and verify that both the chosen witness and its measurements stay fixed.

**Done when.** Selecting each row identifies the right feature, layer and rule in the saved report.
Stale or missing geometry cannot highlight the wrong object. No report action changes the board.

### 171. Replay preview, cancellation and undo sequences

**Status:** open

**Do.** Generate bounded, seeded action sequences against `RoutePreviewController` and
`StatefulMockLive` with a separate model of the board, rules, preview revision, approved copper
and undo depth. Interleave preview, edit, replace, cancel, discard, failed verification, Apply,
repeat Apply and Undo. Include a late completion from an older request. Key results by board and
sidecar contents, selected variant, loads and effective settings. Inaccessible input invalidates
approval. Report partial writes and uncertain rollback explicitly. Add item 92's native zone
commit cases when that path exists.

**Tests.** Deliberately accept a stale result and make the suite catch it. Include a gained and a
lost pad group with no net count change, a failed second output and an edit followed by a revert.
Persist a minimal failing sequence and replay it without sleeps. Check current legal transitions
against the live editor separately from the mock suite.

**Done when.** Every rejected action leaves board and undo history untouched or reports a failed
rollback. One approved Apply makes exactly one undoable change. CI replays the sequence from a
clean state, with live checks and skips named separately.

### Phase X (2026-12-17). Work left in pull request descriptions

This pass covers all 264 descriptions through #265. Phase R covered the pre-shipping sections
through #252. A merged implementation can still lack a test on a real board. Keep its dated
closeout and assign the missing work here. Check any newer evidence before repeating a run.
The routing, determinism and PC measurement rules in [AGENTS.md](../AGENTS.md) apply throughout.

### 172. Reconcile the missing +3V3 layer transition on Glasgow

**Status:** done 2026-12-17

**Cause, 2026-12-17.** The [trace](../bench/sweeps/2026-12-17_glasgow-transition/README.md)
reproduces the session from [#263](https://github.com/lfarrand/hyperroute/pull/263).
Two changes in one wave of via reduction used the same B.Cu path on `glasgow_revC` net `+3V3`.
The second change removed the last via to a 0.1 mm In2.Cu track at (86.2, 98.8) mm.
KiCad counted that track as a separate group. The router counted only the 4 open pads.
The router now checks both endpoints against the current tree before it accepts the second change.

**Glasgow, 2026-12-17.** The through via at the bend also contacts U30-C10 on F.Cu.
The export report now checks each layer in the via span.
At `ef5d5c3e`, KiCad 10.0.9 and the router agree on 96 pads together and 3 open pads.
U30-D6, U30-F8 and U30-H6 remain open.
The ledger matches all 67 open edges on the board by endpoint.
The score rose from 742 to 744 of 811 with no new DRC errors.

**Tests, 2026-12-17.** The two-path test reproduced the isolated track with 1 and 4 threads.
The new check kept all copper together in both runs and with a third path at the bend.
KiCad 10.0.9 and `copper_connected()` agreed on all three via cases.
Only the through via connected In2.Cu to B.Cu.
The Glasgow sessions and expansion counts match with 4 and 32 workers.

Two more synthetic cases found a lost pad during via removal and a missed contact at the edge of a via.
Cleanup and export now check the pad copper against the via on each applicable layer.

**Result after item 41, 2026-12-17.** At `b4746063`, the [Glasgow ledger](../bench/sweeps/2026-12-17_glasgow-transition/default-endpoints.json) matches all 66 open edges by endpoint.
KiCad counts 745 of 811 connections. The router counts 813 of 879.
Both find the same four groups on `+3V3`. The three open pads above remain.
The fix keeps the In2.Cu track on the tree and connects U30-C10.

The [default runs](BENCHMARKS.md#item-172-glasgow-17-december-2026) cover all 29 boards.
KiCad found no new DRC violations. Three sessions changed. Only Glasgow gained connections.
Confirm the process for the via in pad at U30-C10 with the supplier before production.

**Do.** Follow that net through the original board, DSN, router trees, SES and KiCad import.
Record the endpoints, layers, via spans and connected pad groups at each step. Reduce the first
disagreement to a fixture. Fix the responsible reader, writer, router or scorer. Keep the extra
edge visible in the ledger until it can be attributed. Item 127 can audit the other pads meanwhile.

**Tests.** Coincident tracks on different layers stay disconnected. Add a through via, then a blind
via that misses one layer. Check each result with `copper_connected()` and KiCad after import.

**Done when.** The fixture and Glasgow agree with KiCad by connected group and the ledger accounts for every open edge.

### 173. Check disclosed fab tiers against the original board rules

**Status:** done 2026-12-17

**17 December 2026.** [PR #268](https://github.com/lfarrand/hyperroute/pull/268)
separates the internal checks from native KiCad DRC. In the trial with the #263 router,
the standard tier connected all 1,458 connections on `video`.
KiCad reported 250 new error entries with 241 distinct signatures.
The [tier checks](../bench/sweeps/2026-12-17_fab-tier-checks/README.md) cover
29 boards under the strict rules and each of the three tiers. All 15 complete
boards kept the same session under each tier. No tier gave an additional
complete result that passed the original rules.

The CLI, saved plan and audit share the internal checks. A tier request gives
exit 3 for a rule failure or 2 until KiCad checks the result.
The benchmark keeps separate results for native DRC and class width.
The error list gives the affected nets and identifies each solder mask bridge
as a rule breach.

**Why.** [#263](https://github.com/lfarrand/hyperroute/pull/263) deliberately relaxed sizes on the
11 incomplete KRT boards. Under the original rules `--fab-tier standard` added 2,678 DRC findings
and `advanced` added 3,020, each on six boards. The default was clean. The HDI run was partial.
[#249](https://github.com/lfarrand/hyperroute/pull/249) added disclosure. Check what the caller
can tell about the result before accepting it.

**Do.** Replay strict and each requested tier on the same inputs. Attribute new clearance, width
and solder-mask findings to the changed nets and dimensions. Distinguish a disclosed relaxation
from an unintended rule breach. Preserve the source rules. Make the CLI, plan, audit and benchmark
agree on which rules were checked. Never count a board that fails its original DRC as a clean win.

**Tests.** Cover a protected net class, a board minimum, a mask bridge, a legal relaxation and an
incomplete check. Compare the verdict, exit status and per-net disclosure with native KiCad DRC.

**Done when.** All 29 boards have strict and tier results, every new finding is accounted for and no failing or unchecked result is labelled clean.

### 174. Run native stages from a saved routing plan

**Status:** done 2026-12-20

**2026-12-20, PR #338.** [PR #338](https://github.com/lfarrand/hyperroute/pull/338) binds
saved routing plan stages to native differential-pair routing and skew tuning, single-ended
and bus length or delay matching, route via-reduction checks, escape lanes and teardrops
(`src/native_plan.hpp`, `src/native_plan.cpp`, `src/routing_plan.cpp`, `src/cli.cpp`).
`RoutingPlanRunner::run` enforces item 164 input eligibility (`require_routing_input`)
before native validation and execution, and unsupported zone refill fails plan validation
before execution. Accepted PCB text, session copper, options and net protection commit or
roll back atomically. Live CLI replay at one and four threads on a synthetic four-layer
fixture produced byte-identical `.ses` and `.kicad_pcb` files with zero KiCad 10.0.9 DRC
errors and zero unconnected items on both direct and imported copper, and a failed middle
stage rolled back without partial edits. See the
[native stage limits](USER_GUIDE.md#native-stages-in-a-saved-plan).

**Why.** [#220](https://github.com/lfarrand/hyperroute/pull/220) deferred the native stage
handlers. [#251](https://github.com/lfarrand/hyperroute/pull/251) added the CLI. At `c9c3e97d`
`src/cli.cpp` disables pairs and length matching in the generated plan and calls `runner.run`
without registering handlers. `src/routing_plan.cpp` rejects those stages when enabled, as well
as requested teardrops, via reduction and zone refill. Item 91 covers individual switches.

**Do.** Bind each requested stage to its native operation, including pair tuning. Pass the
accepted board and its rules to the next stage. Report what ran, what changed and why anything
was refused. Roll back a regression atomically. Keep unsupported requests explicit and preserve
the existing default. Document the supported combinations and saved-plan behaviour.

**Tests.** Run a saved plan through the real CLI. Exercise each handler, a failed middle stage,
a missing refill backend and a replay at one and many threads. Check copper and imported DRC.

**Done when.** Each supported stage runs from a saved plan, replay gives identical copper and rejected stages leave no partial edits.

### 175. Check inferred regions against labels and draw the floorplan

**Status:** open

**Why.** [#236](https://github.com/lfarrand/hyperroute/pull/236) left the labelled comparison
and SVG for a second PR. `src/place_route_loop.cpp` now calls `discover_functional_regions`.
The region code supplies classification and rules, but the preview and comparison are still due.

**Do.** Freeze independent part, region and net labels before tuning. Include the demos and KRT
boards, mixed motor channels and a board with no classification evidence. Report ambiguous and unclassified
cases separately. Compare with item 47's proposed 90% agreement and list each disagreement.
Produce its optional SVG from the same block assignments, with fences, sides, holes, DNP parts
and a domain legend. Use the labels for items 96 and 102 without training on the test split.

**Tests.** Check a mixed board, explicit groups, a missing label and conflicting hints. Repeated
exports must match byte for byte. Turning the preview on must leave weights and placement intact.

**Done when.** The labels, per-board errors and reproducible SVGs are filed and item 47's preview has no placement side effects.

### 176. Qualify the part-data cache in real runs

**Status:** open

**Why.** [#241](https://github.com/lfarrand/hyperroute/pull/241) delivered the library, fetcher
and recorded-response tests. It deferred the live census, cache population and manual audit.
After item 91, verify the full path from a board to the cache used by placement.

**Do.** Count distinct parts, missing manufacturer numbers and usable matches on all 29 boards
before fetching. Record both providers' current terms, request limits, permitted reuse and cost.
Send only the public part identifiers needed for lookup. Keep credentials and private
designs out of logs. Populate each demo cache where permitted. Record first-run calls and
charges and replay offline. Check 50 values across part
types against the cited manufacturer sheets, including units, package and operating conditions.

**Tests.** Include a corrected value, no citation, a typical value in a maximum field, an
unreachable provider and repeated placements. A complete cache and placement off each make zero calls.

**Done when.** Demo replays match without calls, at most two checks in 50 are wrong and no typical rating is used as a maximum.

### 177. Check inferred branch currents against independent loads

**Status:** open

**Why.** [#242](https://github.com/lfarrand/hyperroute/pull/242) deferred validation against
real loads. A part rating alone cannot establish the current a branch carries.

**Do.** After items 5 and 176, freeze independent loads and operating conditions on at least
three authorised boards. Keep the reference loads out of inference. Compare every branch with
its reference before and after any explicit overrides. Record the limiting part, derivation,
unknowns, each underestimate and the distribution of overestimates. Correct unsafe estimates
before relying on them for sizing. Keep the board files private.

**Tests.** Exercise a shared feed, unequal branches, missing data and a zero load. Check that
item 17 receives the intended current per connection and missing part data preserves the baseline.

**Done when.** Three independent board comparisons meet item 44's no-underestimate rule and every reference branch has a traceable result.

### 178. Score missing and full placement on all eight demos

**Status:** open

**Why.** [#237](https://github.com/lfarrand/hyperroute/pull/237) deferred the eight-demo trial.
[#238](https://github.com/lfarrand/hyperroute/pull/238) supplied the evaluator and #251 tested
the CLI on a small board. Item 89 covers zone and keepout forwarding. Item 175 supplies labels.

**Do.** Run item 46's missing-part and full-placement cases with the designer coordinates
hidden from the placer. Save separate input and reference hashes. Route the controls and candidates
under identical rules. Include the 19 off-board parts on `multichannel_mixer`. Compare uniform
and inferred weights against item 47's loop area, decoupling distance and completion criteria.

**Tests.** Moving only the withheld reference coordinates must leave the prepared input and result
unchanged. Check fixed parts, fences, overlap, filled zones, connectivity and DRC for each board.

**Done when.** All eight comparisons report legal placement, routed counts, length, score correlation and each miss against item 46's proposed bars.

### 179. Validate thermal placement and the closed loop on routed copper

**Status:** open

**Why.** [#244](https://github.com/lfarrand/hyperroute/pull/244) supplied the thermal placement
kernel and [#250](https://github.com/lfarrand/hyperroute/pull/250) the correction loop. The
real-board comparison needs verified solver cases (150), checked currents (177), the placement
controls (178) and post-refill copper checks (17).

**Do.** Compare the kernel's ordering of 20 candidate placements per board with full solves.
Report rank correlation against item 48's proposed 0.9. Run `multichannel_mixer` in missing mode
and at least one power board with independent currents. Compare the designer, non-thermal and
thermal placements under the same rules. Record every correction, remaining shortfall, routed
count, vias, length, simulated temperatures and PC resources.

**Tests.** Check the zero-power control, two copper weights, a failed correction and the
round limit. Verify final copper capacity after refill, connectivity, hard constraints and DRC.

**Done when.** The ranking study and both closed-loop comparisons are filed, with no unmet hard constraint or undersized branch on an accepted result.

### 180. Bound memory for the corridor overlap profile

**Status:** open

**Why.** [#111](https://github.com/lfarrand/hyperroute/pull/111) identified a quadratic
memory cost. In `src/corridor_profile.hpp` the fixed-order simulation appends a successor
for every overlapping search pair. A pass with P mutually overlapping searches needs P(P−1)/2 entries.

**Do.** Bound storage for the opt-in profile. Compare a compact or recomputed dependency
schedule with the existing calculation. If an exact result cannot be produced within the
budget, report it as unavailable with the reason. Never treat missing dependencies as
parallel work or use the estimate as permission to route overlapping nets together.

**Tests.** Compare no overlap, all overlap, shared net order, equal finish times and a forced
small budget. Record peak storage on synthetic tiled `video` through 16×. Keep ordinary routes identical.

**Done when.** Storage stays within the stated bound and every reported scheduling count agrees with the exact small-case reference.

### 181. Check the sequential stop rule on tiled video

**Status:** open

**Why.** [#171](https://github.com/lfarrand/hyperroute/pull/171) asked how the stop window
scales. [#252](https://github.com/lfarrand/hyperroute/pull/252) set 40 million expansions
per cleared conflict for sequential negotiation. The [S14 study](../bench/sweeps/2026-12-15_s14-tiled-video-two-level/README.md)
examined a different question under wide batches.

**Do.** Use item 91's switch and `--no-wide-batch`. Record the four-pass window, the change in the best
conflict count and `window_effective_exp_per_cleared` from `tools/tail_pricing.py` on
synthetic `video` at 2×, 4×, 8× and 16×. Compare the current rule with stopping disabled at
the same expansion budget. Record later recoveries, lost connections and work saved per size.

**Tests.** Pin the pass-ten boundary, exact equality, zero cleared and disabled cases. A wide-batch
control must ignore this rule. Qualify a proposed change on all 29 real boards before adoption.

**Done when.** Each size has a replayable stop decision and the evidence supports retaining or revising the threshold.

### 182. Qualify optional routing modes and audit verdicts on all 29 boards

**Status:** open

**Why.** [#246](https://github.com/lfarrand/hyperroute/pull/246),
[#247](https://github.com/lfarrand/hyperroute/pull/247),
[#248](https://github.com/lfarrand/hyperroute/pull/248) and
[#249](https://github.com/lfarrand/hyperroute/pull/249) left real-board runs outstanding.
A default session cannot exercise an option that is off. Items 91 and 174 supply the controls
and replay path.

**Do.** On each of the 29 boards compare the strict control with applicable partial vias,
native rules, bus corridors, guides, QFN escape, permitted swaps and audit repairs. Replay a
saved plan. Show which features actually fired, or why they did not apply. Include the four
`fb_t2q` variants, the QFN cases and a BGA with explicit span rules. Reconcile audit verdicts
with original-rule KiCad DRC, refilled connectivity and per-net changes. Use item 173's
distinction between strict and escalated outcomes when reporting any relaxed trial separately.

**Tests.** Include a forbidden swap, a blind via that misses the target layer, a reversed
guide and a rejected repair. Verify accepted swaps against the declared groups and ECO report.
Check thread-count equality, disabled-mode identity and rollback.

**Done when.** All 29 rows show applicability, verdict, connectivity, vias, expansions and DRC, with every discrepancy explained and no unsafe option promoted.

### 183. Trace earlier KRT connection losses by physical pad

**Status:** open

**Why.** [#100](https://github.com/lfarrand/hyperroute/pull/100) recorded ten lost OrangeCrab
connections and [#104](https://github.com/lfarrand/hyperroute/pull/104) four on `esp_prog`,
`watchy` and `ulx3s`. Lee accepted the rule fixes. [#98](https://github.com/lfarrand/hyperroute/pull/98)
also found sensitivity to settlement order. Counts alone cannot show which losses persist today.

**Do.** Match the historical before/after pad groups against item 127's current ledger. Identify
recovered, still open and unmatchable cases separately. Retain local clearance, mask and unique
pad membership. Replay any surviving displacement with the first changed settlement and its
blockers. Check the archived clean-branch priority experiment before proposing another one.

**Tests.** Repeat a pad token with the physical terminals held fixed. Compare settlement order,
connectivity and session bytes. Keep distinct physical pads sharing a printed number separate.

**Done when.** Each historical loss has a pad-level disposition and the repeated-token regression passes without weakening a rule.

### Phase Y (2026-12-20). AI layout benchmark adapter, comparator and sign-off gates (items 184 to 191)

Eight items (**184 to 191**) from the Parallel CLI `ultra` deep-research report ([REPORT.md](research/ai-pcb-layout-boards-2026-12-20/REPORT.md)) and our direct read-only source inspection ([NOTES.md](research/ai-pcb-layout-boards-2026-12-20/NOTES.md)) of `mgwalkerjr95/ai-pcb-layout-boards` (`afedc4a3`, pushed 2026-12-18). Because that repository declares no licence (`license: null`), no board, project, Gerber or judge script from it is copied into this repository. Every new C++ check and fixture here is written independently under our clean-room rules, and all standing gates of [AGENTS.md](../AGENTS.md) hold: zero new KiCad `10.0.9` DRC violations on all 29 boards, `1t == Nt` determinism, `>= 90%` C++ and `>= 80%` Python changed-line coverage, and `tools/check_options.py` parity for every new CLI switch.

### 184. External end-to-end layout benchmark adapter for `ai-pcb-layout-boards`

**Status:** open

**Added 2026-12-20 (Cathode research, [NOTES.md](research/cathode-2026-12-20/NOTES.md)).** When the starting kit supplies a companion `.kicad_sch` (`buck`, `iox32`), also run `kicad-cli pcb drc --schematic-parity` (item 198) alongside `same_rules_drc.py`, and report both via count and total track length side by side against all published runs (noting that Cathode achieved `29` vias on `buck` via top-layer power-stage pours, while its channel-ordered `iox32` layout used `35` vias at the longest track total, `954.4 mm`).

**Why.** Item 133 evaluates fixed-placement autorouter corpora (`autorouter-bench`, `pcb-corpus`, `PCBWorld-Bench`). `mgwalkerjr95/ai-pcb-layout-boards` tests full physical design from unplaced fixed-circuit starting kits (`buck/start`, `iox32/start`, `nvme/start`) as well as 23 placed layouts, judged by an immutable-circuit referee (`referee.py --finished`), a canonical DRC harness (`same_rules_drc.py`), and a drawn-copper scorer (`score.py`). Because the repository states no licence (`license: null`), HyperRoute must evaluate it from a user-supplied local checkout outside this repository.

**Do.**
- Add `tools/ai_layout_bench.py` accepting `--checkout DIR` (verifying and recording the external commit SHA and input file hashes without copying or modifying any upstream file).
- Support two distinct evaluation tracks in an isolated scratch folder:
  1. `place-route-pour` on the three unplaced KiCad starting kits (`buck`, `iox32`, `nvme_bridge`): run HyperRoute's deterministic `--place`, `--auto-planes`, routing, and KiCad `10.0.9` zone refill end to end.
  2. `route-only` on stripped copies of the 23 placed boards: hold component placement fixed and measure routing and pour refill alone.
- Invoke the checkout's `referee.py --finished`, `same_rules_drc.py` (recording both raw KiCad DRC categories and the judge's filtered count), and `score.py` as external processes alongside HyperRoute's own new-DRC-by-identity check. Record stage commands, expansion budgets, KiCad `10.0.9` version, and output hashes.

**Tests.** Offline unit tests in `tests/python/test_ai_layout_bench.py` using synthetic starting-kit and judge stubs built inside the test: verify both tracks, isolated scratch execution, raw-versus-filtered DRC reporting, non-zero refusal on a missing or dirty checkout without `--allow-unpinned`, and zero writes inside `--checkout`.

**Done when.** The adapter passes offline unit tests with `>= 80%` Python coverage, copies zero unlicensed files into the repository, and documents the exact replay commands for both tracks in [OTHER_ROUTERS.md](OTHER_ROUTERS.md).

### 185. Add `gpuroute` to the cross-router benchmark harness with backend provenance

**Status:** open

**Why.** `mikehoyer/gpuroute` (`MIT`, `v0.3.1` of 2026-12-14) is a public C++ PathFinder autorouter, placer, fanout tool and DC sign-off kit supporting CPU, ROCm HIP and CUDA execution via a KiCad JSON export/route/import pipeline. It is not yet supported in `tools/other_routers.py`. Furthermore, `ai-pcb-layout-boards` showed that wrapper scripts and agent runs can substitute a fallback router or skip zone refill without recording which backend produced the final copper.

**Do.**
- Extend `tools/other_routers.py` to fetch and build `mikehoyer/gpuroute` at the latest `master` tip (or `--releases` tag) outside the repository, starting with its deterministic CPU backend (and an explicit opt-in ROCm HIP label on Lee's PC when requested).
- Add an out-of-process `gpuroute` runner path in `tools/other_routers.py` / `tools/bench.py` that handles KiCad `10.0.9` rule-area export compatibility (`GetDoNotAllowZoneFills` fallback), passes `--no-drc --no-fill` to `gpuroute-import`, and refills zones and scores DRC through `bench.py`'s common KiCad `10.0.9` pipeline.
- Record backend provenance (`backend`, `binary_sha256`, exact stage commands, exit codes, and any format downgrade or wrapper shim) for every external router row in `bench.py` JSON output.

**Tests.** Unit tests in `tests/python/test_tools.py` covering `other_routers.py` manifest generation for `gpuroute`, KiCad 10 export/import wrapper arguments, failed-stage attribution, and backend provenance serialization.

**Done when.** `tools/other_routers.py update --only gpuroute` builds a working manifest entry, `tools/bench.py` scores `gpuroute` cleanly under KiCad `10.0.9` with stage provenance recorded, and [OTHER_ROUTERS.md](OTHER_ROUTERS.md) documents the setup and caveats.

### 186. Verify finished boards against the input circuit, footprints and locks (`--verify-against-input`)

**Status:** open

**Why.** An exact clearance verifier and KiCad DRC check the output board against itself; neither detects whether placement, copper normalization, ECO swaps, or format downgrade silently deleted a pad, mirrored a footprint, shrank a courtyard to hide an overlap, moved a locked connector, edited the board outline, or merged two nets. In `ai-pcb-layout-boards`, `referee.py` enforced those invariants via rigid least-squares pad-pose fitting and caught rotated-drill and plated-pad corner-radius drift during format conversion.

**Do.**
- Add a clean-room C++ board-integrity referee (`--verify-against-input FILE`, also run automatically before native `.kicad_pcb` write-back in `--autoroute` and `--plan` unless explicitly disabled) over `src/kicad_pcb.cpp`, `src/verify.cpp` and `src/board_audit.cpp`.
- Parse the reference input `.kicad_pcb` independently of the mutated working board and check:
  1. Exact component reference set and copper layer count.
  2. Per-component 2D rigid pad-pose fit (`rotation + translation`, determinant `+1`, rejecting unintended mirroring `det = -1` unless the part legally changed assembly side) across all copper pads within `2 µm`, plus pad shape, size, corner radius, drill, plating and layer mask (ignoring paste-only non-copper apertures).
  3. Courtyard preservation (`F.CrtYd` / `B.CrtYd` bounding area and polygon not deleted or shrunk) and positive-area courtyard overlap absence on finished placements.
  4. Locked or fixed component poses (`<= 10 µm` position, `<= 0.05°` angle) and allowed assembly side (`top-only` when declared).
  5. Board outline and cutout geometry preservation.
  6. Exact netlist pad partition preservation, allowing only swaps explicitly listed in an accompanying ECO JSON file from item 70 or item 125.
- Also support comparing a board before and after `kicad-cli pcb downgrade` or cross-format export to flag conversion-induced pad or drill drift.

**Tests.** Catch2 tests in `tests/test_kicad_pcb.cpp` and `tests/test_board_audit.cpp`: clean placed-and-routed board passes; deleted pad, mirrored footprint (`det = -1`), `20 µm` shifted local pad, shrunk courtyard, moved locked connector, altered outline, unauthorized net swap, and authorized ECO pin swap each produce their exact stable refusal or pass verdict. `tools/check_options.py` passes.

**Done when.** `--verify-against-input` and automatic native-pipeline checking detect every synthetic circuit, footprint, courtyard, lock and outline mutation with stable codes, accept authorized ECO swaps, keep default routing byte-identical, and reach `>= 90%` changed-line C++ coverage.

### 187. Pre-flight rule-coverage check for unmatched `.kicad_pro` net-class patterns and slash mismatches

**Status:** open

**Why.** In `nvme/start/nvme_bridge.kicad_pro`, `netclass_patterns` were written without KiCad's hierarchical leading `/` (`USB_D_P` instead of `/USB_D_P`, `LXO` instead of `/LXO`). `USB2`, `USB_SS` and `PCIe` matched zero nets on the board, silently dropping 10 Gb/s differential-pair rules to `Default` while KiCad DRC reported `0` violations.

**Do.**
- Extend native `.kicad_pro` and `.kicad_dru` rule resolution (`src/kicad_pcb.cpp`, `src/dru_rules.cpp`, `src/board_audit.cpp`, and item 104's pre-flight report) to compute a deterministic rule-coverage summary before placement or routing:
  - Per `netclass_patterns` entry and `.kicad_dru` net/class selector: exact matched net count, shadowed patterns (a pattern whose matching nets were all captured earlier), and unused net classes.
  - Emit `preflight.unmatched-netclass-pattern` (and `preflight.unmatched-dru-selector`) whenever a pattern or selector matches zero board nets.
  - Detect hierarchical slash near-matches: when prepending `/`, stripping a leading `/`, or matching the leaf net name after the final `/` would match one or more board nets, name those candidate nets in the diagnostic without silently rewriting the project rules.

**Tests.** Catch2 tests covering `/USB_D_P` against pattern `USB_D_P` (zero matches + exact `/USB_D_P` suggestion), shadowed patterns, a wildcard pattern that matches normally, and a clean project with zero warnings. Default routing stays byte-identical.

**Done when.** Unmatched `.kicad_pro` net-class patterns, shadowed patterns, dead `.kicad_dru` selectors, and missing-slash hierarchy mismatches are reported with exact candidate net names in pre-flight and `--audit-json`, with `>= 90%` changed-line coverage.

### 188. Per-pin loaded power-rail `V_min` sign-off and sense-branch separation

**Status:** open

**Why.** Two opposite DC power-audit failure modes appeared in `ai-pcb-layout-boards`:
1. On `pd-hub`, a board with `0` KiCad DRC errors and `0` opens fed two `0.515 A` USB5744 hubs over a `0.11 mm × 13 mm` `1.2 V` track, dropping their supply pins to `0.890–0.912 V` against a `1.08 V` minimum operating rating, and another run bridged split `3.3 V` pours with a thin series neck.
2. On `buck`, `gpuroute-signoff` emitted false failures because it applied the full `5 A` rail current to high-impedance feedback and bias tracks (`VOUT` sense to `R3/R6`, `VIN` bias to `U1`) and evaluated each via in a 40-via parallel stitching array as a single `5 A` transition.

**Do.**
- Extend `--dc-cases` (`src/thermal_dc.cpp`, `src/current_sizing.cpp`, `src/board_audit.cpp`) so each load case can specify nominal and minimum source voltage (`v_source_min`), optional ground-return net inclusion, and per-device or per-pin minimum supply voltage `v_min` (or read `v_min` from cached part data when present).
- Solve the combined filled-zone, routed-track and plated-via-barrel (`20–25 µm` wall thickness, configurable) resistor network and report the worst-case supplied voltage at **every** participating load pin (`V_pin = V_source_min - ΔV_supply - ΔV_return`) against `v_min`, flagging series necks between split pours.
- Separate power-delivery branches and parallel via groups from zero- or microamp-load high-impedance sense/feedback/bias branches in power-width and via-ampacity audits so sense traces are not charged with full rail current, and add an optional maximum parasitic-resistance assertion (`max_sense_mohm`) on declared Kelvin-sense legs.
- Keep decision 39's simulation disclaimer and serialize copper weights, via wall thickness, temperature and grid pitch in the JSON and HTML reports.

**Tests.** Catch2 tests: (a) analytic strip-plus-via network matching hand-calculated pin voltages within `2%`; (b) a synthetic `1.20 V` dual-load fixture where a `0.11 mm` neck drops one IC below `1.08 V` and fails `v_min`; (c) a `5 A` buck fixture with a `0.20 mm` feedback sense tap and a 10-via parallel stitching cluster producing zero false ampacity failures while tripping `max_sense_mohm` when `50 mΩ` is injected into a Kelvin leg; `1t == Nt` byte-identical reports.

**Done when.** Per-pin `V_min` sign-off, ground-return drop option, parallel-via grouping, and sense-branch separation pass analytic and synthetic tests with `1t == Nt` determinism, decision 39 labels, and `>= 90%` changed-line coverage.

### 189. Whole-channel differential-pair topology, multi-net skew and plug-orientation audit

**Status:** open

**Why.** `src/diff_pair_inspector.cpp` and `src/diff_pair_tuner.cpp` inspect and tune one net pair at a time. On high-speed USB-C and PCIe boards (`pd-hub/checks/pair_lengths.json`, `nvme/two-pass`), a differential channel crosses series AC-coupling capacitors, ESD protection pads and 2:1 muxes/switches (with both plug A and plug B states), spanning two to four distinct net pairs per link. Matching isolated nets left `5.16–5.24 mm` end-to-end channel skew, `4` vs `6` via asymmetry, `> 1.5 mm` T-branched ESD stubs, and high-impedance uncoupled `0.19 mm` pad launches at `0.5 mm`-pitch connectors and QFNs.

**Do.**
- Add a declarative multi-span differential-channel schema (`channels` in `src/routing_plan.cpp` and `--inspect-channel` in `src/cli.cpp` / `src/diff_pair_inspector.cpp` / `src/board_audit.cpp`), linking ordered P/N pin pairs across series two-pin passives and multi-state mux/switch pin mappings (such as USB-C plug A and plug B).
- Report per channel and per mux/plug state:
  1. End-to-end planar length mismatch, via-barrel-included mismatch, via-count balance, and cumulative signed delay skew across all legs (explicitly marking unknown IC/mux internal package delays rather than assuming zero).
  2. P/N polarity inversions across series components or connector pins.
  3. Inline T-stub lengths to protection/ESD or test pads against a configurable stub limit (default `1.5 mm` for high-speed classes, distinguishing flow-through pad routing from T-branches).
  4. Uncoupled launch spans near fine-pitch pads or series components where coupled trace width is retained without single-ended impedance width compensation, plus per-leg reference-plane coverage after zone refill.

**Tests.** Catch2 tests on a synthetic three-leg USB-C SuperSpeed channel (IC → AC caps → 2:1 mux → connector plug A / plug B): verify cumulative skew cancellation vs compounding across caps, plug-B mux path asymmetry, an injected P/N swap, a `2.2 mm` ESD T-stub vs a `0 mm` flow-through pad, and an uncompensated uncoupled pad launch. `tools/check_options.py` passes and default routing is unchanged.

**Done when.** Multi-span differential channels report end-to-end skew, via balance, polarity, ESD stubs, uncoupled launch impedance excursions and reference coverage across mux/plug states in versioned JSON, with `>= 90%` changed-line coverage.

### 190. Gerber sliver-erosion connectivity, hole-class rules, fab surcharges and five-fault self-test

**Status:** open

**Why.** `judge_gerber` in `ai-pcb-layout-boards` exposed four fabrication gaps beyond basic Gerber-to-IPC-D-356 island matching (item 147) and drill aspect ratio (item 158):
1. Two pads joined only by a fragile pour or acid whisker narrower than `min_track_width` (`0.09 mm`) pass geometric overlap connectivity yet open in etching.
2. Fabricators enforce stricter hole-to-copper and hole-to-hole clearances on component PTH holes (`0.28 mm` outer / `0.30 mm` inner, `0.45 mm` hole-to-hole) and NPTH locating holes (`0.20 mm` on inner pours — the surviving violation on the KiCad NVMe board) than on via holes (`0.20 mm`).
3. DRC-clean boards silently trigger extra-cost fabrication processes via small via drills/pads (`< 0.20 mm` drill, or `0.20–0.25 mm` drill with `< 0.45 mm` pad) or via-in-pad / untented vias overlapping `F.Paste`/`B.Paste` that require epoxy-filled and capped vias (`89` vias on `astra-6.3_kicad`, and Glasgow `U30-C10` in item 172).
4. An exported-copper verifier needs an automated seeded-fault harness to prove it catches real fabrication defects without consulting net labels.

**Do.**
- Extend item 147's Gerber/drill checker and `src/board_audit.cpp` / `src/audit_report.cpp`:
  - Re-check physical net connectivity after eroding copper by `0.5 * min_track_width`, reporting `fragile_sliver_connection` with the bottleneck coordinates when connectivity breaks under erosion.
  - Separate component PTH holes, via holes and NPTH holes in fabrication clearance checks (`pth_to_copper_outer`, `pth_to_copper_inner`, `npth_to_copper`, `pth_to_hole`, `via_to_via`) parameterized by dated fabricator capability profiles.
  - Report process-option and surcharge requirements (`small_via_surcharge`, `filled_capped_via_required` when a via sits inside a soldered SMD pad or paste aperture) separately from hard capability failures, never presenting dated profile rules as a live vendor price quote.
  - Build a clean-room five-mutation self-test suite (cut track, two-net bridge, `0.05 mm` pad-gap shift, deleted plated via hole leaving stacked copper pads, and inner-plane island short) plus an optional differential copper-area comparison against `gerbonara` when installed.

**Tests.** Catch2 and Python tests proving `5/5` seeded Gerber/drill mutations fail with their exact localized codes, a `0.04 mm` sliver bridge fails width-eroded connectivity while a `0.15 mm` track passes, PTH/NPTH/via clearances and via-in-pad surcharge flags classify synthetic fixtures accurately, and zero net labels are used to repair open islands.

**Done when.** Width-eroded Gerber connectivity, PTH/via/NPTH hole-wall rules, surcharge-versus-limit classification, and the `5/5` seeded-fault self-test pass in CI with `>= 90%` C++ and `>= 80%` Python changed-line coverage.

### 191. Post-refill via-antipad plane-slot and same-net etching-sliver audit

**Status:** open

**Why.** In `nvme/two-pass` (`fable-5.2_pass2` and `astra-6.3_pass2`), pass-2 inspection of pass-1 boards that already had `0` KiCad DRC errors and `0` opens uncovered two physical layout hazards that item 71's existing `plane_void` and `acute_acid_trap` checks miss:
1. Rows of tightly pitched vias (`0.65–0.80 mm` pitch) merged their plane-clearance antipads on `In1.Cu` (`GND`) into continuous `3.3 mm` slots directly under 10 Gb/s differential pairs and switching loops; widening via pitch to `>= 1.15 mm` restored continuous ground webs between vias.
2. Same-net vias and delay-tuning meander hooks placed `5–50 µm` from a same-net pad passed default KiCad DRC (where same-net clearance is off), creating acute resist slivers and risking etch bridges that short out delay-matching meanders.

**Do.**
- Add `MergedPlaneAntipadSlot` to `src/board_audit.cpp` and `src/audit_report.cpp`: inspect refilled reference-plane polygons (or exact union of via/hole plane antipads where fills are absent) for multi-via merged antipad slots exceeding a configurable length (`default 1.5 mm`) or missing inter-via copper webs, and flag any high-speed, clock or switching-loop trace crossing over the merged slot on an adjacent signal layer.
- Add `SameNetEtchSliver` to `src/board_audit.cpp` and `src/audit_report.cpp`: detect sub-minimum non-overlapping same-net gaps (`0 < gap < min_etch_gap`, default `0.09 mm`) between non-incident segments, meander legs, vias and same-net pads where copper neither cleanly overlaps nor meets minimum etch spacing.

**Tests.** Catch2 fixtures in `tests/test_board_audit.cpp`: (a) a 4-via row at `0.70 mm` pitch under a differential pair triggers `MergedPlaneAntipadSlot` while the same 4 vias at `1.20 mm` pitch preserve `>= 0.15 mm` webs and pass; (b) a meander leg `25 µm` from a same-net pad and a via `15 µm` from a same-net track trigger `SameNetEtchSliver` while cleanly connected pad entries and `0.15 mm`-spaced meanders produce zero findings. Default routing stays byte-identical.

**Done when.** Both findings report exact coordinates, slot/gap dimensions and crossed nets in `--audit-json` and `--report-html`, counts across all 29 benchmark boards are recorded, default routes stay byte-identical, and changed-line C++ coverage is `>= 90%`.

### Phase Z (2026-12-20). Power-stage intent, gate-return loops, Kelvin taps and ordered channels (items 192 to 198)

Seven items (**192 to 198**) from the Parallel CLI `ultra` deep-research report ([REPORT.md](research/cathode-2026-12-20/REPORT.md)) and our direct primary-source verification ([NOTES.md](research/cathode-2026-12-20/NOTES.md)) of `https://cathode.ai` and its public `buck` and `iox32` KiCad artifacts. Every capability here is specified from clean-room functional and S-expression observations with zero cloud or model calls in the placement, routing, pour or verification path. No GPL-3.0 Cathode desktop archive was downloaded or read, and no unlicensed file from `ai-pcb-layout-boards` is copied into this repository. All standing gates of [AGENTS.md](../AGENTS.md) hold: zero new KiCad `10.0.9` DRC violations on all 29 boards, `1t == Nt` determinism, `>= 90%` C++ and `>= 80%` Python changed-line coverage, and `tools/check_options.py` parity for every new CLI switch.

### 192. Terminal-aware power-stage polygon bridges and priority-nested multilayer zone families

**Status:** open

**Why.** In `src/power_planes.cpp`, `classify_power_rail()` excludes `_SW` suffixes, `--auto-planes` restricts 4+ layer pours to inner layers (`In1.Cu`, `In2.Cu`), and sibling zones on one layer must have disjoint outlines. On `buck`, Cathode reached `29` vias (`0` vias on `/SW`, versus `84–287` total vias on all other runs) by synthesizing three local `F.Cu` solid-connect (`connect_pads yes`) polygon pours — a `priority 4` `/SW` bridge joining `Q1`, `Q2` and `L1` without a load-current via, plus `priority 3` `/VIN` hot-loop and `/VOUT` output-bus pours — nested inside a single 4-layer `priority 0` `GND` zone, paired with a 2-layer `In2.Cu`/`B.Cu` parallel `/VOUT` zone fed by `5` vias at `L1`.

**Do.**
- Add a declarative `zone_families` contract in `src/routing_plan.cpp` and synthesis support in `src/power_planes.cpp` and `src/kicad_pcb.cpp` (plus an opt-in `--power-stage-pours` mode for topology-inferred switching stages):
  1. Bind each local copper polygon to required pad terminals, allowed layer sets (including native multilayer `(layers ...)` emission when requested), `connect_pads` mode (`yes`, `thermal`, or `thru_hole_only`), explicit zone `priority` nesting (`SW > VIN/VOUT > GND`), and forbidden load-current via transitions (such as `max_load_vias = 0` on a same-layer `SW` bridge).
  2. Link parallel load-sharing pours across layers (such as `F.Cu` + `In2.Cu`/`B.Cu` output copper) with a deterministic multi-via transfer cluster placed at the designated inductor or load terminal pad (`L1`), sized from declared current under IPC-2152 / barrel rules.
  3. After zone refill, verify in `src/board_audit.cpp` that every required terminal contacts the filled polygon with surviving neck width `>= min_neck_um`, rolling back cleanly if clearance or minimum neck fails.

**Tests.** Catch2 tests on a clean-room 4-layer synchronous buck fixture: verify `0` load vias on `SW`, `priority 4 > 3 > 0` nesting where `F.Cu` `GND` carves cleanly around `SW`/`VIN`/`VOUT`, 5-via parallel output transfer at `L1`, post-refill neck failure detection when an obstacle chokes `SW` below `min_neck_um`, `1t == Nt` determinism, and byte-identical default routes when off.

**Done when.** Priority-nested outer-layer power-stage bridges and linked multilayer output zone families synthesize, refill and pass KiCad `10.0.9` DRC with `0` violations on the buck fixture, default 29-board routes stay byte-identical, and changed-line C++ coverage is `>= 90%`.

### 193. Gate-drive and switching-return loop routing and audit

**Status:** open

**Why.** High-side gate drive (`HG`/`HO`) returns dynamically through the switching node (`SW`/`TS`/`VS`), not `GND`, while low-side gate drive (`LG`/`LO`) returns through `PGND`/`GND` and requires paired return vias at both driver and FET ends if it changes layers. HyperRoute's differential-pair router (`src/diff_pair_router.cpp`) pairs symmetric signal nets referenced to a plane and enforces differential impedance and length matching; encoding `HG` + `SW` as a differential pair or treating `SW` as `GND` expresses the wrong electrical constraint.

**Do.**
- Add `gate_loops` to `src/routing_plan.cpp` (with opt-in topological recognition from driver-to-FET pins in `src/region_infer.cpp`): specify `drive_net` (`driver_pad -> gate_pad`, optionally across a series gate resistor `R_g`), `return_net` (`source_pad -> driver_return_pad`, e.g. `SW` for high-side or `GND` for low-side), `max_separation_um`, optional `same_layer_only`, and `endpoint_return_via_radius_um` when `drive_net` changes layers.
- Guide `drive_net` routing (`src/router.cpp`) within a bounded corridor alongside its `return_net` track or local pour without applying differential-impedance width rules or delay meanders.
- Add `GateLoopHazard` to `src/board_audit.cpp` and `src/audit_report.cpp` computing exact enclosed geometric drive-return loop area (`mm²`), maximum conductor separation, and driver/FET endpoint return-via distances on routed and refilled copper.

**Tests.** Catch2 tests on a half-bridge fixture (`HG`–`SW` top-layer pair, `LG`–`GND` inner-layer crossing, plus a series gate resistor): a tight co-routed return passes, a DRC-clean `HG` routed away from `SW` or an `LG` crossing missing one endpoint `GND` via fails `GateLoopHazard` with exact `mm²` loop area, `1t == Nt` holds, and default routing stays byte-identical.

**Done when.** Asymmetric high-side (`HG`–`SW`) and low-side (`LG`–`GND`) gate loops route within their return corridors and report exact loop area and endpoint return-via checks with `0` new KiCad DRC violations and `>= 90%` changed-line coverage.

### 194. Physical Kelvin sense-tap and quiet-zone copper topology contracts

**Status:** open

**Why.** Item 188 separates high-impedance sense branches from load branches in DC voltage-drop calculations, and item 67 supports net-tie rules, yet a single-net feedback or current-sense trace (`/FB` or `/VOUT` sense) can pass `0` DRC, `0` opens, and `< 50 mΩ` trace resistance while physically tapping `/VOUT` right at the noisy inductor pad (`L1`) instead of downstream at the output filter capacitor (`C6`) away from `/SW`. Netlist connectivity cannot tell those two same-net copper attachment points apart.

**Do.**
- Add `sense_taps` contracts in `src/routing_plan.cpp`, `src/router.cpp`, `src/verify.cpp` and `src/board_audit.cpp`:
  1. Specify `sense_pin` (e.g. `U1:FB` or `R_top:1`), `allowed_tap_pads` (e.g. `C6:1`), `forbidden_shared_load_pads` (e.g. `L1:2`), and optional `quiet_keep_away` nets/zones (`SW` copper and pours with `min_clearance_um`).
  2. When routing `sense_pin` onto a poured or multi-pad power rail, restrict legal target terminals to `allowed_tap_pads` and penalize or forbid entering `quiet_keep_away` envelopes around switching copper.
  3. On a finished board, extract the physical copper graph of tracks, vias and refilled zone polygons to verify that the first junction between the sense branch and main load-carrying copper occurs within `tap_radius_um` of `allowed_tap_pads`, and audit role-aware local decoupling loops (`IC_supply_pin -> cap_pad_1 | cap_pad_2 -> IC_return_pin` routed copper + via loop length).

**Tests.** Catch2 tests holding the netlist fixed on a regulated output rail: tapping `VOUT` at `C6:1` away from `SW` passes; moving the tap endpoint to `L1:2` on the same `VOUT` net (still `0` DRC and `0` opens) triggers `SenseTapViolation`; routing `/FB` over the `SW` pour triggers `QuietZoneViolation`; default routing stays byte-identical.

**Done when.** Physical sense-tap branch verification, router target restriction, switch-node quiet keep-away and routed decoupling loop-path checks pass unit tests with `1t == Nt` determinism and `>= 90%` changed-line coverage.

### 195. Ordered repeated-channel placement macros with routed wirelength comparison

**Status:** open

**Why.** On `iox32` (119 footprints, 32 LED channels), Cathode placed `D1–D32` on one collinear row (`y = 23.90 mm`, `90°`) in strict channel order `0..31` with `U1`/`U2` and `100 Ω` series resistors aligned behind them, yielding `35` vias (`22/32` channels with `0` vias), but its `954.4 mm` track length was the longest of all ten runs (`524.3–954.4 mm`). HyperRoute's analytical placer (`src/placer.cpp`) has block boxes (`FloorplanBlock`) and item 125 swaps already-placed allow-listed equal parts, neither of which places multi-part repeated channel slices as a pitch- and rotation-locked ordered array or exposes the wirelength trade-off of enforcing channel order.

**Do.**
- Extend `FloorplanSpec` (`include/kr/placer.hpp`, `src/placer.cpp`, `src/placement_io.cpp`) with `channel_arrays` (explicitly declared or deterministically discovered in `src/region_infer.cpp` from isomorphic `k = 0..N-1` multi-part channel subgraphs anchored to connector pin order or reference indices):
  - Support 1D linear rows and 2D grids with configurable pitch, uniform member rotations, and fixed relative intra-channel member offsets (such as series resistor `R_k` inline behind `D_k`), legalized cleanly against courtyards, locked connectors and board edges.
  - Support three modes in `src/placer.cpp` and `tools/placement_eval.py`: `free` (no array order), `soft` (quadratic penalty toward monotonic array slots), and `hard` (exact pitch- and rotation-locked macro legalization), reporting the HPWL, routed track-length and via-count delta across all three modes so the wirelength cost of visual channel order is explicit.
- Keep `channel_arrays` opt-in so unconstrained wirelength/thermal placement remains the default.

**Tests.** Catch2 and Python tests on a clean-room 16-channel expander + resistor + LED fixture: verify isomorphic 16-slice discovery, exact collinear `y` and uniform rotation in `hard` mode, zero courtyard overlaps, `1t == Nt` and input-permutation invariance, and reported routed wirelength vs via deltas across `free`, `soft` and `hard` modes.

**Done when.** Explicit and inferred repeated-channel arrays legalize cleanly in `soft` and `hard` modes, `PlacerReport` and `placement_eval.py` report the routed wirelength and via trade-off against `free` placement, default placement stays byte-identical when off, and changed-line coverage is `>= 90%` C++ / `>= 80%` Python.

### 196. Switching commutation-loop copper geometry and calibrated partial-inductance audit

**Status:** open

**Why.** In `ai-pcb-layout-boards`, `buck/start/TASK.md` ranked input switching-loop inductance (`C1–C3`, `Q1`, `Q2` and return) and `SW` ringing first among physical judging criteria, yet Cathode's `buck/REPORT.md` explicitly left loop inductance and ringing unsimulated. Item 102 checks pad-center polygon area during placement, and `src/thermal_dc.cpp` solves DC resistance and steady-state heat; no HyperRoute check extracts the actual high-`di/dt` commutation loop over routed and refilled copper or estimates partial loop inductance in nanohenries.

**Do.**
- Add a two-stage commutation-loop check in `src/board_audit.cpp`, `src/audit_report.cpp`, `src/region_infer.cpp` and `src/cli.cpp`:
  1. **Geometric commutation-loop audit (exact):** from declared or topology-inferred half-bridge / buck / boost commutation loops (`C_in_pos -> switch_high -> switch_low -> C_in_neg`), trace the minimum-impedance closed AC current path across outer copper, vias and the nearest continuous inner return plane (`In1.Cu` at stackup dielectric height `h`), reporting planar loop area (`mm²`), vertical loop flux area (`length * h`), via transitions in the pulsed `di/dt` path, and any return-plane slot crossing (linking to item 191).
  2. **Calibrated PCB partial-inductance estimator (`L_pcb_nh`):** compute a deterministic partial-inductance estimate from the extracted 3D copper filament/sheet loop and stackup `h` using closed-form rectangular-loop / parallel-plate inductance equations with stated validity bounds. Report `L_pcb_nh` separately from unmodeled component package inductance (`L_pkg_nh`), label every figure as an unvalidated electromagnetic estimate per decision 39, and refuse to emit a `V_overshoot` or ringing pass/fail claim when switching edge rate (`di/dt`) or `L_pkg_nh` is unspecified.

**Tests.** Catch2 verification against analytical closed-form inductance benchmarks (a coplanar rectangular loop in free space and a wide microstrip trace over a solid return plane at `h = 0.21 mm` vs `h = 1.065 mm`): assert monotonic ranking across tight same-layer + `In1.Cu`-shielded loop (`< 2 nH`), wide unshielded loop, and via-broken loop; verify refusal of ringing sign-off without `L_pkg_nh` and `di/dt`; `1t == Nt` deterministic.

**Done when.** Commutation-loop copper geometry and calibrated `L_pcb_nh` match analytical reference cases within stated bounds, rank controlled buck loop layouts monotonically, keep PCB vs package inductance and simulation disclaimers explicit, and reach `>= 90%` changed-line C++ coverage.

### 197. Semantic pin-1 orientation and connector-polarity silkscreen audit

**Status:** open

**Why.** Item 71's `SilkscreenHazard` (and item 126's text-height and under-body checks) verify only manufacturing clearances: a DRC-clean `+` label placed beside a `GND` pin or a rotated QFN/MOSFET missing a visible external pin-1 dot passes every current check. Cathode's `buck` board added explicit `F.SilkS` polarity/rating labels (`+`, `GND`, `18-30 V IN`, `5 V / 5 A OUT`) and `gr_circle` pin-1 dots outside `U1`, `Q1` and `Q2`.

**Do.**
- Add `SemanticSilkscreenAudit` to `src/board_audit.cpp` and `src/audit_report.cpp` (reading board-level and footprint-level `F.SilkS` / `B.SilkS` text and graphic primitives from `src/kicad_pcb.cpp`):
  1. **Pin-1 / cathode orientation witness:** for polarized multi-pin ICs, QFNs/SONs, MOSFETs, diodes/LEDs and polarized capacitors, check that a visible silkscreen pin-1/cathode dot, tick, chamfer or `+`/`K` glyph exists on the component's assembly side outside the opaque component body and exposed solder pads, and stands strictly closer to pin 1 (or cathode/anode per glyph semantics) than to any other pin.
  2. **Connector terminal polarity witness:** parse polarity tokens (`+`, `-`, `GND`, `VIN`, `VOUT`, `VBUS`, voltage strings) near power connectors and terminal blocks, account for `B.SilkS` horizontal mirror transforms, and flag any polarity glyph whose nearest connector pad belongs to a contradictory net (`+` or positive rail label nearest a `GND` or negative pad, `-`/`GND` nearest a positive supply pad, or equidistant ambiguous placement within `0.5 mm` tie margin).

**Tests.** Catch2 fixtures: (a) DRC-clean connector with `+` and `GND` swapped fails `PolarityLabelMismatch`; (b) back-side mirrored connector with valid `B.SilkS` `+` passes; (c) QFN whose only pin-1 mark lies hidden under its body fails `HiddenPin1Marker` while an external `gr_circle` dot near pad 1 passes; default routing is unchanged.

**Done when.** Pin-1 visibility and connector-polarity association checks pass front-side, rotated and back-side mirrored fixtures, emit object-linked findings in `--audit-json` and `--report-html`, leave routes byte-identical, and reach `>= 90%` changed-line coverage.

### 198. Schematic-to-board parity and multilayer zone conversion gate

**Status:** open

**Why.** `tools/kicad_roundtrip.py` and `tools/kicad_noswig.py` run `kicad-cli pcb drc` without `--schematic-parity` even when `.kicad_sch` sits beside `.kicad_pcb`. Meanwhile, Cathode's `buck` and `iox32` deliverables showed two real format-boundary risks when crossing KiCad `10.99` (`(version 20261031)`, `generator_version "10.99"`) and KiCad `10.0` (`(version 20260206)`): schematic parity fails when `.kicad_sch` and `.kicad_pcb` sit at mismatched format versions, and a board converter can preserve pads and netlists (passing item 186's pad/footprint referee) while silently dropping layers from a multilayer `(layers "F.Cu" "B.Cu" "In1.Cu" "In2.Cu")` zone, altering `priority` nesting, or changing `connect_pads` thermal vs solid settings (`iox32` uses solid `connect_pads yes` on `F.Cu` and thermal reliefs on `B.Cu`).

**Do.**
- Extend `tools/kicad_roundtrip.py` and `tools/kicad_noswig.py` with an opt-in `--schematic-parity` check (auto-enabled in strict native round-trip checks when a companion root `.kicad_sch` is present and matches KiCad `10.0.9`'s supported schema, reporting a named schema-mismatch refusal rather than a silent skip when `.kicad_sch` carries a newer header).
- Extend `src/kicad_pcb.cpp` and item 186's pre/post-conversion comparator (`src/board_audit.cpp`) to compute a canonical **zone-family semantic signature**: per zone net, expanded copper layer set (`(layer ...)` and `(layers ...)`), `priority`, `connect_pads` mode and clearance, `min_thickness`, `thermal_gap`, `thermal_bridge_width`, `island_removal_mode`, polygon vertex digest, and post-refill filled-copper area/pad-contact parity across native write-back and `kicad-cli pcb downgrade`.

**Tests.** Catch2 and Python tests: (a) native round-trip of a 4-layer `(layers "F.Cu" "B.Cu" "In1.Cu" "In2.Cu")` zone plus side-specific `connect_pads` (`yes` on `F.Cu`, thermal on `B.Cu`) preserves the exact zone signature; (b) dropping `In1.Cu`, changing `priority 4 -> 0`, or flipping `connect_pads yes -> thermal` triggers `ZoneSemanticDrift`; (c) `--schematic-parity` catches a seeded schematic-vs-PCB net mismatch and refuses a `20261031` schematic header cleanly.

**Done when.** Multilayer zone semantic signatures and `--schematic-parity` checks pass C++ and Python unit tests (`>= 90%` C++ / `>= 80%` Python changed-line coverage) and run cleanly on KiCad `10.0.9` demo projects that ship schematics.

## 5. Findings for later stages, and left out on purpose

- **Curved, any-angle and arc traces.** Left out on purpose (also TopoR gap 1, decision 41;
  requires a topological/taut-string geometry engine). Differential pairs (items 56–60), partial-span
  blind/buried/micro vias (item 66) and single-ended/bus length matching (item 69) are now
  scheduled in Phases M and N.
- More parameter tuning. The sweep is done and negative.
- route-rnd, OrthoRoute and the commercial routers in the comparison: they cannot run in this
  environment (see [OTHER_ROUTERS.md](OTHER_ROUTERS.md)).
- pcb-routing (a grid router with negotiated congestion; 200/200 on interf_u with no new DRC
  violation) has been tracked in the comparison since record 0013 (2026-11-19). Its per-size
  clearance fields bear on item 10 and its two-pass search on item 9. Both were read in its
  source on 2026-11-19 and neither is measured here: item 10's "one count map per class" is
  what it does for routed copper, with one clearance for all new nets, which our high-voltage
  classes cannot accept; and it tried and dropped whole-round snapshots on a bus board, a
  warning for item 12. With its `--coarse-first` option it routes coldfire 527/534 with
  no new violation (we route 516), which bears on item 15; see
  [BENCHMARKS.md](BENCHMARKS.md) and [LITERATURE.md](LITERATURE.md), "Second round".
- No work in this plan belongs to another repository.
- Not items, and waiting for Lee: the stray remote branches (decision 8, table in section 6), the
  "Claude VM" deploy key, and the stale clone on the PC. They are listed under item 20's
  housekeeping.
- Published techniques that might serve items 9 to 15 and 19 are collected in
  [LITERATURE.md](LITERATURE.md) (surveyed 2026-11-19). It changes no item's scope, order or
  acceptance test: an item that takes an idea from it measures it like any other candidate.
  Its "Physical analogies" section (2026-11-19) answers whether a simulated electrical discharge
  could find routes: not as a simulation; a field that proposes corridors is the one untried
  idea, and it belongs to items 9 and 11 if it is taken up.
- **Kept for later from the literature page (triaged 2026-11-21, evening; none measured here,
  so the next handover need not triage them again):**
  - Several differently ordered whole attempts in parallel, the best kept by a fixed ranking
    ("Second round", pcb-routing). It buys completion, not speed, and multiplies memory. What
    would bring it forward: item 13 landed with cores left idle, and completion the priority.
  - The leads the fourth round did not follow: pin-access precomputation for item 15's escape
    candidates (the Tao of PAO), RWRoute, VTR 8's lookahead maps, CUGR 2.0; and software
    prefetching in the A* loop, which has no measured figure anywhere. What would bring one
    forward: the item it bears on being taken (15, 11, 9), or a profile on the PC that shows
    cache misses in the loop.
- **A far-off track is no longer fatal but is still slow** (since #33): the tables it reaches
  are bounded at 96 MB each. Sizing them by item count was noted on the project's status page
  as wanting an item of its own and was in no revision of this plan. Kept here, not made an
  item: it is about robustness on unusual input, not the priority (decision 27). What would
  bring it forward: a real board with a far-off item, or item 5's corpus.

## 6. What the plan rests on, and what was not checked

**2026-12-20, Phase Z.** Ran Parallel CLI `ultra` deep research (`trun_a9856c03704240288410518f0c29c6af`, archived verbatim in [REPORT.md](research/cathode-2026-12-20/REPORT.md) with [PROMPT.txt](research/cathode-2026-12-20/PROMPT.txt)) and verified primary sources directly on `https://cathode.ai` (`sitemap.xml`, `/`, `/download`, `/pricing`, `/demo`, `/case-studies/two-hour-pcb-race`, `/resources/`, `/resources/pcb-trace-resistance-calculator`, `/terms`, `/privacy`, and HTTP `HEAD` headers on `api/download` and `api/desktop-source`) and on the two public Cathode KiCad boards (`buck` and `iox32`) in an external read-only checkout of `mgwalkerjr95/ai-pcb-layout-boards` at `afedc4a3609ed79e24eb3a4a68dcc72a877f2152` ([NOTES.md](research/cathode-2026-12-20/NOTES.md)). Documented the live `2026-12-20` update on `/case-studies/two-hour-pcb-race` (`5 min 42 s` on 18 parts vs `15 min 47 s` on 19 parts in `REPORT.md`'s cached copy). Deduplicated every candidate against `main` (`6041429`) and items `1`–`191`, added Phase Z (`items 192–198`) and dated notes (`140, 170, 184`), updated [OTHER_ROUTERS.md](OTHER_ROUTERS.md), `STATUS.md`, and `docs/research/README.md`, and ran `tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`, and `tools/check_options.py` in native WSL Ubuntu ext4 storage. **Cathode's desktop installer and GPL-3.0 `cathode-desktop-d6b698ead031676696191ac70870a96db747ec0c.zip` source archive were neither downloaded nor inspected, zero files from `ai-pcb-layout-boards` were copied into this repository, no C++ code was compiled or changed, and no board was routed or timed for this plan update.**

**2026-12-20, Phase Y.** Ran Parallel CLI `ultra` deep research (`trun_a9856c0370424028829c14dfc5fb5c15`, archived verbatim in [REPORT.md](research/ai-pcb-layout-boards-2026-12-20/REPORT.md) with [PROMPT.txt](research/ai-pcb-layout-boards-2026-12-20/PROMPT.txt)) and inspected a shallow clone of `mgwalkerjr95/ai-pcb-layout-boards` at `afedc4a3609ed79e24eb3a4a68dcc72a877f2152` outside the workspace ([NOTES.md](research/ai-pcb-layout-boards-2026-12-20/NOTES.md)). Checked GitHub repository metadata and licences for `mgwalkerjr95/ai-pcb-layout-boards` (`license: null`), `mikehoyer/gpuroute` (`MIT`, pushed 2026-12-14), `spikonado/sprocket` (`FSL-1.1`), `BackplaneWorks/Backplane` (`MIT` workspace, `GPL-3.0-or-later` KiCad fork), and `mixelpixx/KiCAD-MCP-Server` (`MIT`). Cross-checked every candidate against `main` (`6e7fa7df`) and items `1`–`183`, updated [OTHER_ROUTERS.md](OTHER_ROUTERS.md), `STATUS.md`, and `docs/research/README.md`, and ran `tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`, and `tools/check_options.py` in native WSL Ubuntu storage. **No file from `ai-pcb-layout-boards` was copied into this repository, no upstream judge or `gpuroute` binary was executed, no C++ code was compiled or changed, and no board was routed or timed for this plan update.**

**2026-12-17, Phase X.** Screened the complete description text of all 264 PRs from #1 to #265
(#139 was an issue). After #265 merged at `c9c3e97d`, 256 were merged, #261–#264 open, and
#41, #59, #60 and #129 closed without merging. Checked candidate work against later PRs,
the plan, sources, tests and tracked results. The earlier Phase R pass covered shipping notes.
This pass also covers deferred second PRs, limitations and omissions in test sections. The scope
was descriptions as stored, including the abrupt end of #200. Review threads were outside it.

The four open PRs have since merged. #264 fixed the race (`eb68da8d`), #263 supplied the
ledger (`8548fb91`) and #262 exposed the experimental switches (`2411159e`). #261 closed
item 88 (`405fe26a`). Items 41 and 81 are in progress.

For the closed PRs, #41 has the alternative in #42 and #52, #59 has the symmetry test
in 97, #60 has later CI work in #142 and #202, and #129 has the GPU findings in #133 and
#176. No discarded patch is revived. The crossing-pour case (#17) already belongs to 93, and the independent thermal
comparison (#234) to 150. The missing-mode legalizer issue in #250 was fixed by #251. The
new items describe work to do. No new run on a board or claim of speed follows from this review.

**2026-12-17, Phase W.** The [review and coverage record](research/tool-trawl-2026-12-17/README.md) identifies the pinned inputs, the full-plan pass, targeted source checks and experiments. Published thermal data and Sculta logs remain third-party evidence. No native Sculta speed comparison, FYTA simulation or independent HyperRoute thermal solve was run for this update. None of the new readers is implemented here.

**Written on 2026-12-16 (night; Phase V, items 150 to 161; `main` = `d59a3ce9`):** by two read-only sessions that each read one clone as text (`anarthrous-eda/FYTA` at `dc904df9`, 524 files; `wrong-nebula/sculta` at `bdf85539`, 460 files) and compared it with this repository; by checking their main claims about this repository by hand, with `grep` and by reading the lines they cite; and by reading the figures they quote in the clones' own files. `tests/python/test_briefs.py` and `tests/python/test_dev_dashboard.py` were run. **Nothing from either tool was run, built or installed; no figure of theirs was reproduced; the primary sources of FYTA's measured boards were not read; no C++ code was compiled or changed and no board was routed.** Large parts of both clones were not read, and each note lists them. Lee's four answers of the same night (decisions 39 and 42, items 104, 136, 155 and 162) are recorded as he gave them.

**Written on 2026-12-16 (evening; review of the work and Phase U, items 127 to 149; `main` = `d59a3ce9`):** by four read-only audits of the 48 items not done against the code, tests, records and pull requests (items `5, 7, 17, 20, 41, 81–84` and Step `K2`; `88–97`; `98–115`; `116–126`), whose main claims were then re-checked by hand with `grep` and by reading `bench/history/pc/0026` and `bench/history/krt-boards/0019`; by ten Parallel CLI deep-research runs (`parallel-cli research run`, processors `pro` and `pro-fast`), whose prompts and reports are kept as received under `docs/research/parallel-deep-research-2026-12-16/`; by fetching the main sources the reports name to confirm that they exist; and by reading every recommendation against the code and items `1`–`126` before it became an item. `tests/python/test_briefs.py` and `tests/python/test_dev_dashboard.py` were run. **No C++ code was compiled or changed, no board was routed or timed, no figure in a research report was reproduced, and KiCad 11 was not installed.** Two audit claims could not be confirmed and were left out of the review notes (on items 99 and 107).

**Written on 2026-12-16 (consolidated sprint closeout reconciliation; `main` = `713f881e`, post-PR `#258`):** by inspecting `git log --oneline c76daf1b..HEAD` (55 merged PRs since `c76daf1b`, 113 PRs across the 13–16 December sprint), verifying `pc/0022`–`pc/0026`, `krt-boards/0015`–`krt-boards/0019`, and `bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md`, reconciling all 126 plan items (`78 done`, `6 in progress`, `41 open`, `1 blocked`), rebuilding `Order of work`, `Dependency graph`, and `Lanes` across `docs/PLAN.md` and `STATUS.md`, updating `docs/NEXT_STEPS.md`, `docs/NEXT_STEPS.html`, `docs/BENCHMARKS.md`, and `docs/KRT_PARITY.md`, and running `tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`, `tests/python/test_tools.py`, `tools/check_options.py`, and `tools/check_version.py --sources`. **No C++ code was compiled or changed and no board was routed or timed in this pure docs/dashboard reconciliation PR.**

**Written on 2026-12-16 (Phase T, items 116 to 126 — `kicad-pcb-workflow` feature-parity trawl;
`main` = `b95aeeaf`):** by trawling `https://github.com/hminhphi/kicad-pcb-workflow` (`7d457ccd`,
MIT) and `https://github.com/hminhphi/kicad-power` (`12bd2987`) via Parallel CLI (`parallel-cli
search`) and read-only GitHub API raw-file inspection, cross-checking every candidate against
`main` (`b95aeeaf`) and items `1`–`115`, adding Phase T (`items 116–126`) to `docs/PLAN.md` and
`STATUS.md`, and running `tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`,
`tools/check_options.py`, and `tools/check_version.py --sources`. **No C++ code was compiled or
changed, no board was routed or timed, and existing items `1`–`115` were left untouched for the
consolidated post-benchmark reconciliation PR.**

**Written on 2026-12-16 (Phase S, items 98 to 115 — Copperhead feature-parity trawl; `main` =
`e11bff3e`):** by trawling `https://github.com/copperheadhq/copperhead` (`main` `f6a29b36` /
`v0.15.1`, unmerged `pcb-placement` `313cc2a6`, unmerged `issue-141-layout-quality`),
`copperheadhq/copperbench`, `copperheadhq/PCBGolf`, `https://copperhead.sh/`, and
`https://docs.copperhead.sh/` via Parallel CLI (`parallel-cli extract` / `parallel-cli search`) and
read-only GitHub API inspection, cross-checking every candidate against `main` (`e11bff3e`) and
items `1`–`97`, adding Phase S (`items 98–115`) to `docs/PLAN.md` and `STATUS.md`, and running
`tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`, `tools/check_options.py`, and
`tools/check_version.py --sources`. **No C++ code was compiled or changed, no board was routed or
timed, and existing items `1`–`97` were left untouched for the consolidated post-benchmark
reconciliation PR.**

**Written on 2026-12-16 (Phase R, items 88 to 97 — PR `#1`–`#252` shipping-fix audit; `main` =
`8d88aa04`):** by fetching all 251 pull requests (`#1`–`#252`, open and closed) via the GitHub API,
reading every PR's "What I would fix before it ships" / "Before shipping" section, verifying each
candidate against live `main` (`8d88aa04`) and existing items `1`–`87`, adding Phase R (`items
88–97`) to `docs/PLAN.md` and `STATUS.md`, and running `tests/python/test_briefs.py`,
`tests/python/test_dev_dashboard.py`, `tools/check_options.py`, and
`tools/check_version.py --sources`. **No C++ code was compiled or changed, no board was routed or
timed, and existing items `1`–`87` were left untouched for the consolidated post-benchmark
reconciliation PR.**

**Written on 2026-12-15 (reconciliation through PRs #197–#201, Phase O complete, and Phase P items
79 to 84 `MC7`–`MC10` / `GPU1`–`GPU2`; `main` = `76149457`):** by reading the repository, merged
pull requests `#198` (Step K2 Cause #2 `plan_no_terminal_pad_access()`, `pc/0021` and
`krt-boards/0014`), `#199` (Step MC6(a) Zen 5 AVX-512 / AVX2 SoA exact-copper clearance), `#200`
(Step MC5 opt-in `--parallel-astar` single-CCD `Q=8` sharded parallel A*), and `#201` (210-run
exclusive Step M2 qualification under `bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/`), and
running `tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`, `tests/python/test_tools.py`,
and `tools/check_options.py`. **Nothing in Phase P items 79 to 84 is built, routed, or timed; no
C++ code was compiled or changed in this docs-only reconciliation.**

**Written on 2026-12-14 (reconciliation through PR #186 and Phase O items 73 to 78, `MC1`–`MC6`;
`main` = `c818e5cb`):** by reading the repository, merged pull requests `#164` (C3 / item 39),
`#157` (C6 / item 16), `#184` (S5 / `pc/0019`, `krt-boards/0012`), `#185` (M3 CCD1 pinning sweep +
`--pin-main-cpu`), `#186` (C7 / `pc/0020`, `krt-boards/0013`), and open PR `#187` (`dafcb29c`,
Steps S9/S10/MC1), and running `tests/python/test_briefs.py`, `tests/python/test_dev_dashboard.py`,
`tools/check_options.py`, and `tools/check_version.py --sources`. **Nothing in items 74 to 78 is
built, routed, or timed; no C++ code was compiled or changed in this docs-only reconciliation.**

**Written on 2026-12-13 (Step K3 / decision K4: items 65 to 72, Phase N, and decision 41; `main`
= `30798399`):** by reading the repository, inspecting the 21 `.kicad_pcb` files and `corpus.json`
under `bench/corpus/krt/`, reading Step K1's cause ledger on `origin/step-k1-krt-cause-ledger`
(PR #154 against `krt-boards/0008`), and running the Python brief, option and dashboard test
suites (`test_briefs.py`, `test_checks.py`, `test_dev_dashboard.py`). **Nothing was built,
routed or timed, and no KRT or TopoR binary was executed.**
- **Read in the repository:** `AGENTS.md`, `STATUS.md`, `docs/NEXT_STEPS.md`, `docs/KRT_PARITY.md`,
  `docs/TOPOR_COMPARISON.md`, `docs/PLAN.md` (sections 1, 3, 4, 5, 6 and items 15–17, 42–64),
  `bench/corpus/krt/README.md`, `bench/corpus/krt/corpus.json`, schema headers of all 21 KRT
  `.kicad_pcb` files, `tools/dev_dashboard.py` and `tests/python/test_briefs.py`.
- **Verified directly from `bench/corpus/krt/`:** KiCad file versions (`20211014` on
  `fb_t2q_human`, `20241229` on `flat_hierarchy`, `haasoscope_pro_max_test` and `sonde_u`,
  `20260206` on the other 17), six `.kicad_pro` files, zero `.kicad_dru` files, eleven `(stackup`
  tables, six boards with `(keepout` rule areas, two boards with copper pour zones
  (`flat_hierarchy` and `sonde_u`), and K1's 1,045-open classification (666 `boxed-in` [633 BGA],
  199 grid `no-terminal`, 80 `fine-pitch`, 68 `congestion` [54 `fb_t2q_*`], 29 `no-blocker`
  [`fb_t2q_*`], 3 copper-graphic `no-terminal`, plus 249 opens on power/ground rails across six
  multi-layer boards).
- **Not checked:** no C++ code was compiled or changed; no board was routed; no PC timing was run;
  every cost/effort estimate in items 65–72 is a planning estimate, not a measured schedule; and
  every KRT or TopoR feature description remains from the documented readings in
  [KRT_PARITY.md](KRT_PARITY.md) and [TOPOR_COMPARISON.md](TOPOR_COMPARISON.md).

**Written on 2026-11-23 (items 42 to 49, decisions 35 to 40; cloud workspace, no KiCad; `main`
= `94b14aa`):** by reading, by one web search, and with one run: `pytest tests/python` (the
count is in the pull request), which holds the checks of the table, the order, the graph and
the lanes. **Nothing was built, routed, placed, simulated or timed, and nothing was run on
Lee's PC.**
- **Lee's words** in section 1 and in decisions 35 to 40 are copied from the chat of that
  morning, with their times. Everything else in those items is the writing session's reading
  or proposal, and each bar is marked as a proposal.
- **Read in the repository:** `AGENTS.md`; this file's section 3, section 4's table, order of
  work, graph and lanes, the sections of items 17, 31 and 36, and sections 5 and 6; the
  parsers and the cases of `tests/python/test_briefs.py` that check this file; the lines of
  `README.md`,
  [ARCHITECTURE.md](ARCHITECTURE.md) and [USER_GUIDE.md](USER_GUIDE.md) that mention placement
  or a `.kicad_pcb` reader. **Read in pull request #83** (open, not merged): its decision 34
  and the placement and decisions parts of its `docs/KRT_PARITY.md`. The other open pull
  requests were read only for whether they add an item or a decision number: none adds an
  item; #83 adds decision 34.
- **From the web search:** four sources, by abstract or project page, none in full
  ([LITERATURE.md](LITERATURE.md), "Placement and board thermals"). Cypress's repository page
  was fetched once for its licence line.
- **Not checked:** whether KiCad 10.0.8 applies a session's placement on import; which fields
  the demos' parts carry; whether KiCad holds a dissipated power anywhere; any material
  constant; the standards for the test boards item 45 names; which open thermal solver could
  serve as the independent one; Cypress's licence file, its input format and its benchmark
  boards; KiCad Routing Tools' placement source; any parts database, its terms or its fields;
  whether three boards with independently known currents can be found (item 44's Done when rests
  on it); and how a convolution is made to give the same bits on every platform (item 48). No
  item's cost in time or memory was estimated: there is no figure to estimate from. - **Added at
  12:02 UTC the same day**, after Lee's answers of 11:59, 12:00, 12:06 and 12:07 UTC (decision 38, item
  43): the front pages of pcbparts.dev and zenode.ai were fetched once each, and the
  descriptions of six of their tools, as connected to Lee's desktop app, were read. No call was
  made to either service, and neither's terms, privacy policy or API documentation was read.
  That the router has no network code was checked by searching `CMakeLists.txt`, `src/` and
  `include/kr/` for HTTP, socket and TLS libraries: none is named.
- **Left alone on purpose:** item 17's section and row (decision 38 answers one of its open
  questions; its text still lists the three candidates); `AGENTS.md` (its reading list for
  [LITERATURE.md](LITERATURE.md) does not name items 42 to 49, and its "Specctra DSN in, SES
  out" does not yet name the `.kicad_pcb` path Lee chose: pull request #83 edits that file).

**Written on 2026-11-21, night, with pull request #58 (the account of #56 and #58 in section 1
and the six notes):** by reading both diffs and by runs on a cloud machine (GCC, KiCad 10.0.8):
each pull request against its base on all 8 demos and the synthetic interf_u-rules and
StickHub-rules, sessions and expansions compared; #58 also with `--escape-planner` on coldfire,
at one thread, and with `RouterOptions::self_check` on (zero differences on every board). The
speed figures are the other agent's, from Lee's PC, and were not repeated by the session that
wrote this, except where STATUS.md says so. Not checked: the weekly gates; any board of Lee's.

**Written on 2026-11-21, evening, for the forced revision (cloud workspace, no KiCad; `main` =
`170c3ee`; Lee's priority: speed on the PC):** by reading, and by two scripts. Nothing was
built, routed or timed, and nothing was run on the PC: no session was linked to it.
- **Run:** `pytest tests/python` (the count is in the pull request); a script over the 35
  revisions of this file (finding J7); a search of the open items for timings stated on the
  cloud machine (J6); the figures of record 0015 read from its JSON for item 9.
- **Status pages and older plans traced:** the project's status page of 15:35 UTC and three of
  its four archive pages in full, and this file's 35 revisions. 15 entries: 3 done (each checked
  in the repository), 4 in the plan or superseded, 8 lost and restored (J1 to J5, the bars, the
  far-off track).
- **Research pages:** the project's `claude/RESEARCH*` pages are copies of, or pointers to,
  what #19, #21, #23, #24, #47 and #51 put in the repository; none was re-read, and none adds
  an item. Read up to 2026-11-21.
- **Literature page:** [LITERATURE.md](LITERATURE.md) as on `main`, by its headings, its two
  ranked lists and its "What we would do" and "Leads not followed" sections, and its 9
  revisions for deletions. In the plan: 16 entries. Never taken up: 7, of which 4 are taken in
  (two candidates for item 28, a note on item 9, clang-cl in item 32) and 3 kept for later
  (section 5). Lost from the plan: 1 (item 13's reading). Lost from the page: none.
- **Every open item's Why, Do and Done when** was searched for what decision 24 made stale and
  for files that are not there; items 9, 10, 13, 20, 27, 28, 29, 32, 33 and 34 were changed,
  each change dated. **Not re-read line by line:** items 5, 7, 11, 12, 14 to 19, 24, 30 and 31.
  Item 12's **Done when** already gives the PC's figure; item 20's benchmark "on the VM" has a
  dated note; items 14 to 19 state no time on a cloud machine that the search found.
- **Not checked:** whether the implementing session can reach the PC; whether clang-cl is
  installed there; whether `/arch:AVX512` builds with the installed MSVC; what
  `tools/bench_history.py` needs changed for a PC series (the item says what it must do, not
  how); the fourth archive page of the status notes (three sections on #47 to #51, read in the
  repository instead); the stray branches. (Lee's local clone was looked at once he connected its folder, at 17:45 UTC: `main` at `170c3ee`, clean, no untracked or ignored Markdown file.)

**Read on 2026-11-21, about 17:00 UTC, for the refresh of the briefs (cloud workspace, no
KiCad; `main` = `170c3ee`):** every Markdown file of the repository was listed (66) and the 19
that are ours were read or, for the long ones, read by heading and searched; the 47 under
`docs/research/` are third-party and were left out. Nothing in this file was changed but this
paragraph: no item is added, dropped, renumbered or reordered here.
- **R3 of the 2026-11-20 paragraph below is closed:** the three weekly gates were run by hand on
  `main` at `ad5cfd7` on 2026-11-21 and passed (runs 44917389070, 44917391665, 44917393882).
- `main`'s CI on `170c3ee`: all eight required checks green (read from the API).
- `pytest tests/python`: 328 passed, 21 skipped on `170c3ee` (run). The C++ build and `ctest`
  were not run: no source or tool changed.
- [STATUS.md](../STATUS.md) at the root now holds what is dated: what is merged, what is open,
  what needs Lee and the latest figures. `tests/python/test_briefs.py` fails unless its order
  of work names this file's items that are not done.
- Found and not settled here: seven measurements wait for Lee's PC and are in no item (the
  first benchmark record there, a harness that runs on Windows, and five re-measurements).
  STATUS.md lists them; the next revision of this plan gives each a home.

**Written on 2026-11-21, later (items 32, 33 and 34, from the fourth literature round):** the
three items were written by reading, and this pull request builds and times nothing.
`tests/python/test_briefs.py` passed (37 cases) on this revision; the C++ build and `ctest`
were not run for it, since no source or tool changed. Every figure in the items' **Why** is
another program's, cited in [LITERATURE.md](LITERATURE.md), "Fourth round" (pull request #47),
except the 1.14x of pull request #44. **One part of item 33 is already measured, in a pull
request of its own (#50):** its count 1, built and counted the same day on all 8 demos (72.7 to
76.9% of the A* loop's legality tests skippable, none wrongly). Unrun: counts 2 and 3 of item
33, and all of items 32 and 34.

**Written on 2026-11-21 (items 30 and 31, decisions 25 and 26, one bullet in item 11):** by
reading, with one run: `pytest tests/python` (322 passed, 20 skipped), which holds the checks of
the table, the order, the graph and the lanes. Read in the source: the cost types and the stale
tolerance (`src/router_internal.hpp`, `src/router_search.cpp`) and the grid cap
(`include/kr/router.hpp`). Not checked: every share and gain item 30 quotes is item 8's or
another router author's, from before items 9 and 23; no source on multilevel routing was read;
no board larger than video was routed; no tiling tool exists yet.

**Read on 2026-11-20, about 19:30 UTC, when the handover was run again (cloud workspace, no
KiCad):** nothing reordered the work. Three things were found by reading and two are fixed in
the same pull request: the lane table and the waves were checked by nothing (now by
`tests/python/test_briefs.py`), and items 23 and 27 share the report (section 4, under the lane
table). The third is not fixed: the full gate last ran on `main` at `1be83dc`, before #33
changed the router, and the planner and incremental gates have never run on `main` (their first
scheduled runs are Monday 2026-11-23). Run the three by hand on `main` before the first
pull request of wave 1 that changes output merges, and give the runs' links there.

**Run on 2026-11-20, evening, on Lee's PC (for item 22, decisions 19 and 20):**
- A Release build with Visual Studio 18 2026 in `D:\hr-sweep`, outside the clone; the sweep, the
  determinism check on two boards and coldfire again in the opposite order
  ([PERFORMANCE.md](PERFORMANCE.md), "On Lee's PC"). 26 routing runs in all.
- The clone was not changed by the session. Lee pulled it to `ca58967` while the sweep ran; the
  router had been built before that, and no file under `src/` or `include/` differs.
- Not run: video's determinism check; any repeat beyond coldfire at 1 and 8 threads; anything on
  an idle PC. The bars of decision 19 and item 27 are targets set from these measurements, not
  results. Every run's figures are in `bench/sweeps/2026-11-20_pc-first-sweep/`; the full reports
  and logs are in `D:\hr-sweep` (78 MB) on the PC, where the session may not delete.

**Checked on 2026-11-20, for the gap revision (cloud workspace, 2 cores, no KiCad):**
- `main` at `f9f06f5` builds (Release, GCC); 167 of 167 `ctest` cases pass (run).
- No pull request is open (read, GitHub API); the branches are those of the status notes, with
  #34's and #35's gone.
- Every figure of the gap table was recomputed from
  `bench/history/0013_2026-11-19_pcb-routing-added-all-routers-re-run_cc3b951.json` and agrees
  with [BENCHMARKS.md](BENCHMARKS.md). Nothing was re-run: `main` has had merges since `cc3b951`
  and no benchmark of the 8 demos since record 0013, so whether today's `main` still routes
  2698 rests on the pull requests' own gates.
- H1 and H6 were read in that record; H2 in `src/router_negotiate.cpp`; H3 is arithmetic.
- H4: one read-only query was run on Lee's PC through the desktop app's command tool (processor,
  memory, operating system, the tools on the path, whether the clone's folder exists). Nothing
  was built, changed or run there.
- Not checked: no board was routed; nothing in items 27 to 29 was tried; the width of the ready
  set (item 27) and the share of repeated searches (item 23) are unmeasured; fastroute's and
  pcb-routing's routes were not opened; the branches of item 24 were not fetched; whether the
  implementing session will have the command tool on the PC; whether KiCad is installed there;
  which compiler CI's Windows job uses was not compared with what is on the PC's path.

**Checked on 2026-11-19, in a fresh cloud workspace (2 cores):**
- `main` at `3e7e529` builds (Release, GCC); 161 of 161 `ctest` cases pass.
- No pull request and no issue is open. The last CI run on a pull request passed; the run on
  `main` for #24 was still in progress when read.
- Branch protection, the workflow runs behind G2 and G3, and the tag list were read through
  GitHub's API.
- G1, G4, G5, G6 and G7 were read in the files named. Nothing in G1 to G7 was reproduced by
  breaking something.
- Per-board figures are record 0012's, read from `bench/history/`.
- The clone on Lee's PC, looked at once Lee connected its folder (16:50): on `main` at `3e7e529`,
  level with the remote, nothing modified, no stash, no extra worktree, no lock file under `.git`,
  and every remote branch fetched. It needed nothing. The status notes of 2026-11-18 had it at #7.

**Checked on 2026-11-19, evening, for the next ten (2 cores, no KiCad):**
- `main` at `f8c6c7b` builds (Release, GCC); 164 of 164 `ctest` cases pass (run).
- No pull request is open (read, GitHub API).
- `astar_weight`'s default and the corridor, window, fallback chain were read in the files named.
- The unrouted counts per board are record 0013's and 0012's, read from
  [BENCHMARKS.md](BENCHMARKS.md), not re-run.
- Not checked: no benchmark, gate or profile was run; none of the added steps was tried; the
  frontier-checking paper and the two conflict-based-search papers are still unread.

**Remote branches on 2026-11-19** (decision 8). "Differs" compares the branch tip with the squash
commit of its pull request; a squash-merged branch always shows as unmerged to git.

| branch | tip | against its squash commit | proposed |
|---|---|---|---|
| `docs/physical-analogies-sources` | `084687f`, 2026-11-19 | identical to `3e7e529` (#24) | delete |
| `feature/split-router` | `52ae434`, 2026-11-18 | differs from `50506b4` (#16) in 7 files; the differences read as `main`'s later CI changes missing from the branch, not confirmed line by line | delete after a look |
| `feature/track-pcb-routing` | `6ee752e`, 2026-11-19 | differs from `fb9f7c5` (#20) in 6 documentation files: it carries the second research sweep under a folder name `main` does not have. The same material appears to have landed through #23 under another name; not confirmed | keep until compared |
| `feature/dense-negotiation` | `49930b0`, 2026-11-18 | the branch before item 1's landing branch; differs from `51a5dd7` (#12) in 21 files | delete after a look |
| `feature/quality` | `aa521e6`, 2026-11-17 | has no file that `main` lacks | delete |
| `wip/items-1-2` | `e10c884`, 2026-11-17 | one commit of its own; 10 files under `wip-runs/` found nowhere else | keep until Lee decides |

Nothing was deleted. The cloud session cannot delete a remote branch.

**Not checked on 2026-11-19:**
- No benchmark, no gate run and no other router: KiCad was not installed in the planning session.
- The PC's core count. The shell a session gets on the PC is a 2-core Linux machine beside the
  clone, not Windows itself, so it cannot say, and a thread sweep run in it would measure that
  machine. Item 22's sweep must run the Windows build on the PC proper.
- Whether either weekly gate passes on today's `main` (G2). Item 21 finds out.
- Whether the release workflow works (G3).
- pcb-routing's routes were not opened; item 24's premise rests on its recorded counts.
- F1 and F2 (KiCad's IPC API and SWIG removal) were not re-read on 2026-11-18. Item 7 re-read
  them on 2026-11-19: see its Result.
- This repository holds no board of its own: the two files under `rules/` are corpus boards
  generated from KiCad's demos. So there is no project board for a board-level DRC here.

**Checked on 2026-11-18, for the first plan:** `main` at `ad2ffbd` built and 108 of 108 `ctest`
cases passed; F4, F5 and F9 were run; the other F findings were read. F3 was wrong and is
withdrawn.
