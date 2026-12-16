# Steps S9, S10, and MC1: `--wide-batch` thread and memory scaling (`1t / 4t / 8t / 16t / 32t`) on `coldfire` and `video` (2026-12-14)

Exclusive-PC measurement and gate evaluation for **Step S9 (Plan item 12)**, **Step S10 (Plan item 13)**, **Plan item 64 (`--wide-batch`)**, and **Multicore Plan MC1** on Lee's PC under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) with Step M3 CCD1 main-thread pinning (`--pin-main-cpu 20`, workers unrestricted on `0xffffffff`).

Raw sanitized telemetry for all 35 runs (`2` discarded warm-ups + `33` timed runs, zero local paths): [results.json](results.json).

## Executive verdicts

| Gate | Requirement | Measured Result | Verdict |
|---|---|---|---|
| **Step S9 (Plan item 12)** | `video` negotiation `>= 5.0×` at `8t` vs `1t`, expansions `<= +10%` of sequential default, no fewer routed | Default `--max-scratch-mb 2048` (`4` workers): **`3.43×`** (`83.66 -> 24.40 s`, **SHORT**). Uncapped (`8` real workers, `--max-scratch-mb 24576`): **`5.01×`** (`83.66 -> 16.69 s`, non-overlapping ranges, **MET**; `16t`: **`5.86×`**, `32t`: `5.68×`). Expansions: **`-36.57%`** (`742.3M` vs `1,170.2M`, **MET**). Routed: **`1410/1458`** vs `1429/1458` (**`-19`**, **SHORT** — Step S7). | **Speed & expansion bars MET at 8 real workers (`5.01×`); routed-floor SHORT (`-19`) and default 2 GiB cap limits `video` to 4 workers (`3.43×`)** |
| **Step S10 (Plan item 13)** | Combined late phases `>= 3.0×` at `8t` vs `1t` on `coldfire` and `video` | **Pre-C6 late** (`endgame + 2nd chance + repair + cleanup + cleanup 2nd`): `coldfire` **`1.66×`** (`10.90 -> 6.58 s`), `video` **`2.43×`** (`62.89 -> 25.87 s`). **Full post-neg late** (`+ via pair + layer-change reroute`): `coldfire` **`1.29×`** (`20.06 -> 15.54 s`), `video` **`1.69×`** (`92.03 -> 54.61 s`). Individual batched phases clear `3.0×` (`cleanup` `5.49×` / `5.78×`; `video` `second chance` `4.24×`), but serial `layer-change reroute` (`8.76 s` / `28.42 s`, **41.1% / 39.4%** of 8t router time) and serial `endgame` (`11.95 s` on `video`) cap the combined speedup. | **SHORT on both boards under both definitions** |
| **MC1 Kill Criterion** | Do `8–16` workers beat `4` workers by `>= 25%` on negotiation, or hit DRAM/L3 wall -> promote MC3? | **`video` negotiation:** `8w` beats `4w` by **`-31.6%`** (`24.40 -> 16.69 s`, **`1.46×`**, **PASS**) and `16w` beats `4w` by **`-41.5%`** (`14.28 s`, **`1.71×`**, **PASS**); **`32w` regresses (`14.73 s`)** as Peak Private Commit hits **`18.0 GiB`** (`6.2 GiB` at `8w`, `10.4 GiB` at `16w`, vs `3.7 GiB` at `4w`) and `process_cpu_s` inflates **`+58%`**. **`coldfire` negotiation:** `8w` beats `4w` by only **`-12.6%`** (`6.18 -> 5.41 s`, **MISS**) and `16w` is flat (`5.56 s`, `-10.1%`). | **Mixed (`video` PASSES at `8–16w`, `coldfire` MISSES; `32w` saturates). Prioritize MC2 (serial `layer-change reroute`, ~40% of 8t/16t wall time) AND MC3 (tile-paged scratch to unlock `8–16w` inside 2 GiB without 6–18 GiB RAM bloat)** |
| **Step S8 speed bar (ref.)** | `video` whole-board `>= 3.00×` vs default `32t` | Apples-to-apples pinned `cpu20` vs `def-32t` (`239.81 s`, `0.45%` spread): shipped `wb-4t-2g` (`4w`, `83.73 s`) = **`2.86×`** (**SHORT**); uncapped **`wb-8t` (`72.55 s`) = `3.31×`** (**MET**), **`wb-16t` (`68.57 s`) = `3.50×`** (**MET**), **`wb-32t` (`68.69 s`) = `3.49×`** (**MET**). | **Uncapped `8t/16t` clears `>= 3.00×` (`3.31×–3.50×`); shipped 2 GiB cap (`4w`) falls short (`2.86×`)** |

## Environment, provenance, and Step M2 / M3 protocol checks

- **Commit:** `db388ae71f1841d08edf8e6869ecc05e8ef68102` (`origin/main`, includes Step M3 `#185`, Step S5 `#184`, Step C6 `#157`, Step C3 `#164`, Step K2 `#168`, Step S1 `#181`, Step S3 `#180`, Step S4 `#182`, Step S6 `#146`)
- **Compiler:** `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)`
- **Build flags:** Ninja Release (`-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off`, `KR_BUILD_TESTS=OFF`), built outside the clone
- **Binary:** `3,148,288` bytes, SHA-256 `c5413296e2bbf9b14724308f1e05159602b74588c87edc8c40d3f82cca6e5e53`
- **Host:** Lee's PC — `AMD Ryzen 9 9950X3D2` (16 physical cores, 32 logical processors, dual 96 MiB 3D V-Cache CCDs), 128 GB installed RAM, Windows 11 Pro, KiCad `10.0.8`
- **Slot state:** `exclusive` — `0` competing router, compiler, KiCad, or benchmark processes before and after every block
- **Page mode:** Ordinary pages (no `--large-pages`); `large_pages.status == "off"` and `large_pages.requested == false` verified on **35 / 35** runs
- **Main-thread pinning (Step M3):** Primary thread pinned before `ResumeThread` to CCD1 logical CPU `20` (Core 10, mask `0x100000`, L3 `100,663,296 B`); all worker threads retained unrestricted affinity `0xffffffff`. Live audit across all 35 runs: **`7,949 / 7,949`** main-thread checks `main_mask_ok == true` and **`62,043 / 62,043`** worker-thread checks `worker_all_full == true` (`0xffffffff`).
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified identical before and after both blocks; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout. Block wall-vs-monotonic drift: `coldfire` **`-0.0055 s`** (6m58s), `video` **`-0.0279 s`** (36m48s).
- **Warm-ups (discarded):** 1 full `wb-8t` run on `coldfire` (`21.58 s`) before the `coldfire` block; 1 full `wb-8t` run on `video` (`72.26 s`) before the `video` block.
- **Inputs (KiCad 10.0.8 demos, pours stripped via `tools/kicad_roundtrip.py prepare`):**
  - `kit-dev-coldfire-xilinx_5213`: `266,954 B`, normalized DSN SHA-256 `338c712ec4a7` (exact match to Step M3), rules `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`
  - `video`: `231,276 B`, normalized DSN SHA-256 `49e973e763eb` (exact match to Step M3), rules `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`
- **Determinism & exact baseline verification (35 / 35 runs):**
  - `coldfire` (`16` `--wide-batch` runs across `1t/4t/8t/16t/32t` + warm-up): **100% identical** normalized `.ses` SHA-256 `d58f7e527085`, `129,837,210` expansions, `532/534` routed (exact match to `pc/0019`).
  - `video` (`16` `--wide-batch` runs across `1t/4t/8t/16t/32t` + warm-up): **100% identical** normalized `.ses` SHA-256 `1621f77e11af`, `742,281,059` expansions, `1410/1458` routed (exact match to `pc/0019`).
  - `video` `def-32t` (`3` runs): **100% identical** normalized `.ses` SHA-256 `b3e7b0a092ac`, `1,170,228,205` expansions, `1429/1458` routed (exact match to `pc/0018`).
- **Scratch budget note:** On `video` (`3445 × 1181 × 4` = `16,274,180` cells), `GridRouter::allocate()` computes `per_ctx = 403.53 MiB` (`NodeRec` 16 B + `SiteRec` 8 B/layer + 1 `OccMemo` 8 B), so default `--max-scratch-mb 2048` (`1,830.7 MiB` after `14 B/node` for `ctx_[0]`) caps `workers == 4`. Uncapped arms pass `--max-scratch-mb 24576`, guaranteeing exact `workers == 8 / 16 / 32` (`report["workers"]` verified on every run).

---

## 1. `video` scaling (`3` balanced rotated rounds, `18` timed runs)

Round orders: R1 `[wb-1t, wb-4t-2g, wb-8t, wb-16t, wb-32t, def-32t]`, R2 reversed, R3 cyclic shift by 2. Every arm's spread sat between **`0.45%` and `3.19%`** (well inside the Step M2 `5%` bar).

### Whole-run wall time, CPU utilization, and peak memory (`video`)

| Arm | Flags | Workers | Wall median `[min..max]` (s) | Spread | Router med (s) | vs `wb-1t` | vs `def-32t` | Proc CPU med (s) | Eff. cores (`cpu/wall`) | Task Mgr CPU % (`÷32`) | Peak WS (MiB) | Peak Private Commit (MiB) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `wb-1t` | `--wide-batch -t 1 --max-scratch-mb 24576` | 1 | **176.73** `[176.01..178.23]` | 1.26% | 176.51 | 1.00× | 1.36× | 175.89 | 1.00 | 3.1% | 1,567 | 1,616 |
| `wb-4t-2g` | `--wide-batch -t 32 --max-scratch-mb 2048` | 4 | **83.73** `[83.42..85.25]` | 2.18% | 83.44 | 2.11× | **2.86×** | 181.72 | 2.17 | 6.8% | 3,682 | 3,799 |
| **`wb-8t`** | `--wide-batch -t 8 --max-scratch-mb 24576` | **8** | **72.55** `[71.70..72.75]` | 1.45% | 72.19 | **2.44×** | **3.31×** | 196.20 | 2.70 | 8.4% | 6,177 | 6,346 |
| **`wb-16t`** | `--wide-batch -t 16 --max-scratch-mb 24576` | **16** | **68.57** `[67.59..69.78]` | 3.19% | 68.04 | **2.58×** | **3.50×** | 234.09 | 3.36 | 10.5% | 10,410 | 10,635 |
| `wb-32t` | `--wide-batch -t 32 --max-scratch-mb 24576` | 32 | **68.69** `[68.24..68.77]` | 0.77% | 67.74 | 2.57× | 3.49× | 278.33 | 4.05 | 12.7% | 18,127 | **18,410** |
| `def-32t` | default `-t 32 --max-scratch-mb 2048` | 4 | **239.81** `[239.63..240.72]` | 0.45% | 239.55 | 0.74× | 1.00× | 248.28 | 1.04 | 3.2% | 2,954 | 3,007 |

All pairwise comparisons against `wb-1t` and against `def-32t`, and `wb-8t` / `wb-16t` vs `wb-4t-2g`, have completely non-overlapping `[min..max]` ranges (`faster`). `wb-32t` vs `wb-16t` overlaps (`not resolved`, median `0.12 s` slower).

### Per-phase breakdown and scaling (`video`, median seconds)

| Phase | Expansions | `wb-1t` (s) | `wb-4t-2g` (s) | `wb-8t` (s) | `wb-16t` (s) | `wb-32t` (s) | `1t / 4t` | `1t / 8t` | `1t / 16t` | `1t / 32t` | Pool busy % (`4w/8w/16w/32w`) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `setup + static build` | 0 | 0.692 | 0.668 | 0.650 | 0.679 | 0.647 | 1.04× | 1.07× | 1.02× | 1.07× | 0% |
| **`negotiate` (14 passes)** | **471,814,720** | **83.657** | **24.403** | **16.693** | **14.284** | **14.726** | **3.43×** | **5.01×** | **5.86×** | **5.68×** | **88.1 / 70.1 / 50.0 / 34.6%** |
| `endgame` *(serial)* | 55,755,518 | 11.702 | 11.719 | 11.948 | 11.672 | 11.730 | 1.00× | 0.98× | 1.00× | 1.00× | 0% |
| `second chance` | 133,734,893 | 34.909 | 10.840 | 8.231 | 7.667 | 6.828 | 3.22× | **4.24×** | 4.55× | 5.11× | 83.5 / 61.4 / 41.1 / 25.4% |
| `repair` | 0 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | — | — | — | — | — |
| `cleanup` | 53,108,361 | 12.955 | 3.739 | 2.242 | 1.815 | 1.639 | 3.47× | **5.78×** | 7.14× | 7.91× | 91.0 / 79.0 / 64.5 / 50.8% |
| `cleanup second chance` *(serial)* | 15,867,157 | 3.457 | 3.364 | 3.455 | 3.431 | 3.420 | 1.03× | 1.00× | 1.01× | 1.01× | 0% |
| `via pair removal` *(serial)* | 282,629 | 0.340 | 0.347 | 0.339 | 0.347 | 0.357 | 0.98× | 1.00× | 0.98× | 0.95× | 0% |
| **`layer-change reroute`** *(serial, C6)* | **11,717,781** | **28.633** | **28.217** | **28.423** | **28.041** | **27.960** | **1.01×** | **1.01×** | **1.02×** | **1.02×** | **0%** |
| `export + smoothing + verify` | 0 | 0.124 | 0.125 | 0.125 | 0.125 | 0.125 | 0.99× | 0.99× | 0.99× | 0.99× | 0% |
| **Pre-C6 late** (`eg+2nd+rep+cln+cln2nd`) | **258,465,929** | **62.887** | **29.682** | **25.867** | **24.595** | **23.613** | **2.12×** | **2.43×** | **2.56×** | **2.66×** | 41.8 / 26.3 / 17.6 / 10.9% |
| **Full late** (`+ via pair + layer-change`) | **270,466,339** | **92.026** | **58.226** | **54.611** | **52.985** | **52.147** | **1.58×** | **1.69×** | **1.74×** | **1.76×** | 21.3 / 12.5 / 8.2 / 4.9% |
| **Router total** | **742,281,059** | **176.508** | **83.439** | **72.192** | **68.041** | **67.738** | **2.12×** | **2.44×** | **2.59×** | **2.61×** | — |

### Per-pass negotiation scaling on `video` (median seconds)

| Pass | Nets | Batches | Expansions | `1t` (s) | `4t` (s) | `8t` (s) | `16t` (s) | `32t` (s) | `1t/4t` | `1t/8t` | `1t/16t` | `1t/32t` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `negotiate 1` | 371 | 1 | 20,046,706 | 2.56 | 0.80 | 0.55 | 0.57 | **0.99** | 3.20× | 4.67× | 4.51× | **2.58×** |
| `negotiate 2` | 344 | 4 | 38,982,914 | 6.61 | 1.89 | 1.20 | 1.03 | 1.14 | 3.49× | 5.52× | 6.45× | 5.79× |
| `negotiate 3` | 283 | 4 | 41,447,458 | 7.14 | 2.09 | 1.28 | 1.12 | 1.12 | 3.42× | 5.57× | 6.38× | 6.34× |
| `negotiate 4` | 270 | 4 | 40,107,862 | 7.09 | 1.99 | 1.32 | 1.12 | 1.17 | 3.56× | 5.38× | 6.33× | 6.09× |
| `negotiate 5` | 247 | 4 | 36,508,877 | 6.51 | 1.86 | 1.27 | 1.09 | 1.14 | 3.50× | 5.11× | 5.97× | 5.72× |
| `negotiate 6` | 228 | 4 | 35,691,608 | 6.55 | 1.86 | 1.19 | 1.08 | 1.12 | 3.52× | 5.49× | 6.05× | 5.87× |
| `negotiate 7` | 206 | 4 | 34,647,880 | 6.37 | 1.82 | 1.26 | 1.11 | 1.09 | 3.49× | 5.04× | 5.73× | 5.85× |
| `negotiate 8` | 196 | 4 | 33,935,061 | 6.20 | 1.79 | 1.19 | 1.02 | 1.02 | 3.47× | 5.21× | 6.09× | 6.07× |
| `negotiate 9` | 193 | 4 | 33,156,838 | 6.08 | 1.80 | 1.26 | 1.06 | 1.02 | 3.38× | 4.83× | 5.76× | 5.95× |
| `negotiate 10` | 189 | 4 | 33,803,894 | 6.12 | 1.76 | 1.20 | 1.05 | 0.99 | 3.47× | 5.11× | 5.83× | 6.18× |
| `negotiate 11` | 179 | 4 | 32,060,117 | 5.85 | 1.69 | 1.22 | 1.17 | 1.14 | 3.46× | 4.79× | 5.01× | 5.14× |
| `negotiate 12` | 181 | 4 | 30,887,352 | 5.63 | 1.62 | 1.13 | 0.98 | 0.94 | 3.47× | 4.97× | 5.77× | 5.99× |
| `negotiate 13` | 177 | 4 | 30,684,542 | 5.55 | 1.65 | 1.14 | 0.89 | 0.94 | 3.36× | 4.88× | 6.26× | 5.92× |
| `negotiate 14` | 172 | 4 | 29,853,611 | 5.42 | 1.65 | 1.34 | 0.95 | 0.92 | 3.29× | 4.05× | 5.73× | 5.86× |

Notice **`negotiate 1`** at `32t` (`0.99 s`, **slower than `4t`'s `0.80 s`**): workers `1..31` lazily call `init_ctx()` and zero-fill ~`16.8 GiB` of whole-board anonymous ordinary pages concurrently on pass 1, triggering a simultaneous Windows page-fault storm. Even after pass 1, passes 2–14 plateau at `5.7–6.4×` across both `16t` and `32t` as cross-CCD L3/DRAM traffic, straggler nets, and SMT contention saturate the memory subsystem.

---

## 2. `kit-dev-coldfire-xilinx_5213` scaling (`3` balanced rotated rounds, `15` timed runs)

Round orders: R1 `[wb-1t, wb-4t, wb-8t, wb-16t, wb-32t]`, R2 reversed, R3 cyclic shift by 2.

*Variance note (Step M2 transparency):* During Round 1, two runs experienced transient OS preemption on `cpu20` (`R1 wb-1t`: `wall 44.49 s` vs `main_cpu 41.16 s`, R2/R3 `36.68 / 37.55 s`; `R1 wb-8t`: `wall 30.36 s` with `lcr 17.27 s` vs `main_cpu 24.86 s`, R2/R3 `21.61 / 21.41 s` with `lcr 8.76 / 8.57 s`). Negotiation timings remained tight across all three rounds (`wb-8t` `[5.36..5.45 s]`, `1.67%` spread; `wb-4t` `[6.04..6.20 s]`, `2.52%` spread; `wb-32t` `[5.48..5.58 s]`, `1.78%` spread). All raw runs are kept without exclusion.

### Whole-run wall time, CPU utilization, and peak memory (`coldfire`)

| Arm | Workers | Wall median `[min..max]` (s) | Spread | Router med (s) | vs `wb-1t` | Proc CPU med (s) | Eff. cores (`cpu/wall`) | Task Mgr CPU % (`÷32`) | Peak WS (MiB) | Peak Private Commit (MiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `wb-1t` | 1 | **37.55** `[36.68..44.49]` | 20.80% | 37.35 | 1.00× | 37.16 | 0.99 | 3.1% | 740 | 748 |
| `wb-4t` | 4 | **22.77** `[22.61..24.08]` | 6.48% | 22.50 | 1.65× | 38.02 | 1.67 | 5.2% | 1,691 | 1,709 |
| `wb-8t` | 8 | **21.61** `[21.41..30.36]` | 41.43% | 21.29 | 1.74× | 39.02 | 1.78 | 5.6% | 2,661 | 2,689 |
| `wb-16t` | 16 | **21.34** `[21.34..22.63]` | 6.04% | 21.03 | 1.76× | 43.62 | 2.04 | 6.4% | 4,248 | 4,288 |
| `wb-32t` | 32 | **22.01** `[21.82..22.20]` | 1.73% | 21.72 | 1.71× | 50.53 | 2.30 | 7.2% | 6,930 | 6,985 |

### Per-phase breakdown and scaling (`coldfire`, median seconds)

| Phase | Expansions | `wb-1t` (s) | `wb-4t` (s) | `wb-8t` (s) | `wb-16t` (s) | `wb-32t` (s) | `1t / 4t` | `1t / 8t` | `1t / 16t` | `1t / 32t` | Pool busy % (`4w/8w/16w/32w`) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `setup + static build` | 0 | 0.341 | 0.343 | 0.342 | 0.352 | 0.341 | 0.99× | 1.00× | 0.97× | 1.00× | 0% |
| **`negotiate` (14 passes)** | **87,563,866** | **16.900** | **6.184** | **5.407** | **5.560** | **5.571** | **2.73×** | **3.13×** | **3.04×** | **3.03×** | **70.3 / 42.1 / 26.3 / 17.2%** |
| `endgame` *(serial)* | 3,776,955 | 0.740 | 0.726 | 0.721 | 0.772 | 0.718 | 1.02× | 1.03× | 0.96× | 1.03× | 0% |
| `second chance` | 8,390,083 | 3.213 | 2.140 | 2.127 | 2.164 | 2.169 | 1.50× | 1.51× | 1.48× | 1.48× | 36.8 / 18.3 / 9.2 / 4.6% |
| `repair` | 3,033,959 | 1.425 | 1.203 | 1.276 | 1.191 | 1.312 | 1.18× | 1.12× | 1.20× | 1.09× | 30.5 / 15.1 / 7.6 / 3.8% |
| `cleanup` | 12,907,127 | 2.698 | 0.775 | 0.491 | 0.358 | 0.390 | 3.48× | **5.49×** | **7.54×** | 6.92× | 89.0 / 72.7 / 60.6 / 35.1% |
| `cleanup second chance` | 7,505,724 | 2.849 | 1.990 | 1.968 | 1.989 | 1.991 | 1.43× | 1.45× | 1.43× | 1.43× | 35.6 / 17.9 / 8.9 / 4.5% |
| `via pair removal` *(serial)* | 140,942 | 0.220 | 0.213 | 0.219 | 0.215 | 0.212 | 1.04× | 1.01× | 1.02× | 1.04× | 0% |
| **`layer-change reroute`** *(serial, C6)* | **6,518,554** | **8.940** | **8.922** | **8.755** | **8.602** | **8.780** | **1.00×** | **1.02×** | **1.04×** | **1.02×** | **0%** |
| `export + smoothing + verify` | 0 | 0.047 | 0.047 | 0.048 | 0.047 | 0.047 | 1.00× | 0.99× | 1.00× | 0.99× | 0% |
| **Pre-C6 late** (`eg+2nd+rep+cln+cln2nd`) | **35,613,848** | **10.905** | **6.841** | **6.576** | **6.443** | **6.592** | **1.59×** | **1.66×** | **1.69×** | **1.65×** | 37.5 / 19.5 / 10.6 / 5.7% |
| **Full late** (`+ via pair + layer-change`) | **42,273,344** | **20.065** | **15.959** | **15.543** | **15.254** | **15.571** | **1.26×** | **1.29×** | **1.32×** | **1.29×** | 16.1 / 8.3 / 4.5 / 2.4% |
| **Router total** | **129,837,210** | **37.353** | **22.497** | **21.290** | **21.029** | **21.717** | **1.66×** | **1.75×** | **1.78×** | **1.72×** | — |

On `coldfire`, negotiation passes 10–14 shrink to `42 → 23` nets split across 4 Jacobi waves (`6–11` nets/wave) with a few dominant straggler nets, so negotiation peaks at `8` workers (`3.13×`, `5.41 s`), gaining only `-12.6%` over `4` workers (`6.18 s`) and flattening at `16t / 32t` (`5.56 / 5.57 s`). Just as on `video`, `negotiate 1` regresses at `32t` (`0.48 s` vs `0.25 s` at `8t`) due to lazy whole-board scratch page faults (`6,985 MiB` Peak PF).

---

## 3. Detailed Gate Analysis

### Step S9 (Plan item 12): Negotiation at 8 threads on `video`

- **Negotiation speedup (`8t` vs `1t`):**
  - Default `--max-scratch-mb 2048` (`wb-4t-2g`, `4` workers): `83.66 s` `[83.52..84.24]` -> `24.40 s` `[24.19..24.43]` = **`3.43×`** (`faster`, **SHORT** of `5.0×`).
  - Uncapped `--max-scratch-mb 24576` (`wb-8t`, `8` workers): `83.66 s` `[83.52..84.24]` -> `16.69 s` `[16.09..16.95]` = **`5.01×`** (`faster`, **MET** `>= 5.0×`).
  - Uncapped `wb-16t` (`16` workers): `14.28 s` `[14.18..14.46]` = **`5.86×`**. Uncapped `wb-32t` (`32` workers): `14.73 s` `[14.42..15.17]` = **`5.68×`**.
- **Expansions vs sequential default (`def-32t` / `pc/0018`):** `742,281,059` vs `1,170,228,205` (**`-36.57%`**, **MET** `<= +10%`).
- **Routed connections vs default (`pc/0018`):** `1410/1458` vs `1429/1458` (**`-19`**, **SHORT**; tracked by Step S7).
- **Conclusion:** Wide-batch Jacobi negotiation genuinely reaches `5.01×` at `8` real workers (`5.86×` at `16`), proving the algorithm clears Item 12's speed and expansion bars when not memory-capped — but closing Item 12 still requires either Step S7 to recover the `-19` routed connections on `video` (or Lee restating the bar) AND raising/replacing the default 2 GiB flat-scratch cap (MC3).

### Step S10 (Plan item 13): Late phases at 8 threads on `coldfire` and `video`

- **Pre-C6 late phases (`endgame + second chance + repair + cleanup + cleanup second chance`):**
  - `coldfire`: `10.905 s` -> `6.576 s` (**`1.66×`** at `8t`; `1.69×` at `16t`) — **SHORT** of `3.0×`.
  - `video`: `62.887 s` -> `25.867 s` (**`2.43×`** at `8t`; `2.56×` at `16t`; `2.66×` at `32t`) — **SHORT** of `3.0×`.
- **Full post-negotiation late phases (`+ via pair removal + layer-change reroute`):**
  - `coldfire`: `20.065 s` -> `15.543 s` (**`1.29×`** at `8t`; `1.32×` at `16t`) — **SHORT** of `3.0×`.
  - `video`: `92.026 s` -> `54.611 s` (**`1.69×`** at `8t`; `1.74×` at `16t`; `1.76×` at `32t`) — **SHORT** of `3.0×`.
- **Why it is short:** Batched `cleanup` (`5.49×` `coldfire`, `5.78×` `video`) and `video`'s `second chance` (`4.24×`) already exceed `3.0×`, but three serial bottlenecks dominate at `8t`:
  1. **`layer-change reroute` (Step C6):** `8.76 s` on `coldfire` (`41.1%` of 8t router time) and `28.42 s` on `video` (`39.4%` of 8t router time), running completely serially (`0%` pool busy).
  2. **`endgame` (serial):** `11.95 s` on `video` (`46.2%` of pre-C6 late time at `8t`), `0.72 s` on `coldfire`.
  3. **Low remaining batch width in `coldfire` `second chance` / `repair` / `cleanup second chance` and `video` `cleanup second chance`:** `4.10 s` + `1.28 s` on `coldfire` (`1.48×` / `1.12×`), and `3.46 s` serial `cleanup second chance` on `video` (`1.00×`).

### MC2 counterfactual upside (parallelizing `layer-change reroute`)

| Board & Arm | Current router (s) | Current `lcr` (s, %) | If `lcr` scales `4×` | If `lcr` scales `6×` | If `lcr` scales `8×` |
|---|---:|---:|---|---|---|
| `coldfire` `wb-8t` | 21.29 | 8.76 (41.1%) | `14.72 s` (`-6.57 s`, `1.45×` total; full late `2.24×`) | `13.99 s` (`-7.30 s`, `1.52×`; full late `2.43×`) | `13.63 s` (`-7.66 s`, `1.56×`; full late `2.55×`) |
| `video` `wb-8t` | 72.19 | 28.42 (39.4%) | `50.88 s` (`-21.32 s`, `1.42×`; **`4.71×`** vs `def-32t`; full late `2.76×`) | `48.51 s` (`-23.69 s`, `1.49×`; **`4.94×`** vs `def-32t`; full late `2.98×`) | `47.32 s` (`-24.87 s`, `1.53×`; **`5.06×`** vs `def-32t`; full late `3.09×`) |
| `video` `wb-16t` | 68.04 | 28.04 (41.2%) | `47.01 s` (`-21.03 s`, `1.45×`; **`5.10×`** vs `def-32t`; full late `2.88×`) | `44.67 s` (`-23.37 s`, `1.52×`; **`5.36×`** vs `def-32t`; full late `3.11×`) | `43.50 s` (`-24.54 s`, `1.56×`; **`5.51×`** vs `def-32t`; full late `3.23×`) |

### MC1 Kill Criterion & Memory Scaling (`4` vs `8 / 16 / 32` workers)

| Board | Comparison | Neg. wall (s) | Neg. change | Neg. verdict | Total wall (s) | Total change | Peak Private Commit | Task Mgr CPU % (`÷32`) |
|---|---|---:|---:|---|---:|---:|---:|---:|
| `video` | `wb-8t` vs `wb-4t-2g` | `24.40 -> 16.69` | **`-31.6%` (`1.46×`)** | faster (**PASS `>= 25%`**) | `83.73 -> 72.55` | `-13.4%` (`1.15×`, faster) | `3,799 -> 6,346 MiB` (`1.67×`) | `6.8% -> 8.4%` |
| `video` | `wb-16t` vs `wb-4t-2g` | `24.40 -> 14.28` | **`-41.5%` (`1.71×`)** | faster (**PASS `>= 25%`**) | `83.73 -> 68.57` | `-18.1%` (`1.22×`, faster) | `3,799 -> 10,635 MiB` (`2.80×`) | `6.8% -> 10.5%` |
| `video` | `wb-32t` vs `wb-4t-2g` | `24.40 -> 14.73` | `-39.7%` (`1.66×`) | faster (slower than `16t`) | `83.73 -> 68.69` | `-18.0%` (`1.22×`, faster) | `3,799 -> 18,410 MiB` (`4.85×`) | `6.8% -> 12.7%` |
| `coldfire` | `wb-8t` vs `wb-4t` | `6.18 -> 5.41` | **`-12.6%` (`1.14×`)** | faster (**MISS `< 25%`**) | `22.77 -> 21.61` | `-5.1%` (`1.05×`, not resolved) | `1,709 -> 2,689 MiB` (`1.57×`) | `5.2% -> 5.6%` |
| `coldfire` | `wb-16t` vs `wb-4t` | `6.18 -> 5.56` | `-10.1%` (`1.11×`) | not resolved (**MISS**) | `22.77 -> 21.34` | `-6.3%` (`1.07×`, not resolved) | `1,709 -> 4,288 MiB` (`2.51×`) | `5.2% -> 6.4%` |
| `coldfire` | `wb-32t` vs `wb-4t` | `6.18 -> 5.57` | `-9.9%` (`1.11×`) | faster (**MISS**) | `22.77 -> 22.01` | `-3.4%` (`1.03×`, faster) | `1,709 -> 6,985 MiB` (`4.09×`) | `5.2% -> 7.2%` |

**Architectural takeaways for MC2 and MC3:**
1. **MC2 (Parallel `layer-change reroute`) is the highest-leverage next multicore step:** it alone accounts for **39.4%–41.2%** of `8t/16t` router time on both `video` (`28.4 s`) and `coldfire` (`8.8 s`), keeping whole-run CPU utilization at just **`2.7–3.4` effective cores (`8.4%–10.5%` of 32 threads)** on `video` and **`1.8–2.0` cores (`5.6%–6.4%`)** on `coldfire`. Parallelizing it pushes `video` to **~`45–51 s` (`4.7×–5.5×` vs `def-32t`)** and `coldfire` to **~`14–15 s`**.
2. **MC3 (Tile-Paged Worker Scratch) is essential for shipping `8–16` workers cleanly:** flat whole-board worker scratch costs **`~486–637 MiB/worker`** on `video` (`6.2 GiB` at `8w`, `10.4 GiB` at `16w`, `18.0 GiB` at `32w`), forcing the shipped `--max-scratch-mb 2048` cap to throttle `video` to `4` workers — which leaves `video` short of both Step S9 (`3.43×` vs `5.01×`) and Step S8 (`2.86×` vs `3.31×`). On larger 6–8 layer boards or 16–32 GB machines, flat scratch fails completely. Tile-paged scratch removes the 2 GiB worker cap, eliminates the `negotiate 1` page-fault storm, and cuts per-worker L3/DRAM footprint.
3. **Beyond 16 workers (`16 -> 32`):** flat-scratch `--wide-batch` gives **zero** wall-time gain (`68.57 -> 68.69 s` on `video`, `21.34 -> 22.01 s` on `coldfire`) while adding `+7.8 GiB` RAM on `video` and inflating `process_cpu_s` by `+44.2 s` (`+18.9%`). Scaling cleanly past 16 threads will require MC2 + MC3 + addressing wave stragglers and serial `endgame`.

---

## 4. Per-round chronological log (all 33 timed runs)

### `coldfire` (`exp = 129,837,210`, `.ses = d58f7e527085`, `532/534` routed, `large_pages = off`)

| Round | Arm | Workers | Wall (s) | Router (s) | Neg (s) | Pre-C6 Late (s) | LCR (s) | CPU (s) | Eff. cores | Peak WS (MiB) | Peak PF (MiB) | Drift (s) |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | `wb-1t` | 1 | 44.49 | 44.18 | 17.69 | 16.10 | 9.77 | 41.16 | 0.93 | 740 | 748 | -0.0006 |
| 1 | `wb-4t` | 4 | 22.77 | 22.50 | 6.18 | 6.84 | 8.86 | 38.02 | 1.67 | 1,690 | 1,709 | -0.0003 |
| 1 | `wb-8t` | 8 | 30.36 | 29.98 | 5.41 | 6.65 | 17.27 | 43.56 | 1.43 | 2,661 | 2,689 | -0.0004 |
| 1 | `wb-16t` | 16 | 22.63 | 22.10 | 6.17 | 6.58 | 8.60 | 47.98 | 2.12 | 4,249 | 4,289 | -0.0003 |
| 1 | `wb-32t` | 32 | 22.01 | 21.53 | 5.57 | 6.59 | 8.76 | 50.53 | 2.30 | 6,930 | 6,985 | -0.0003 |
| 2 | `wb-32t` | 32 | 21.82 | 21.25 | 5.48 | 6.39 | 8.78 | 49.48 | 2.27 | 6,997 | 7,054 | -0.0003 |
| 2 | `wb-16t` | 16 | 21.34 | 20.95 | 5.29 | 6.38 | 8.65 | 42.89 | 2.01 | 4,248 | 4,287 | -0.0003 |
| 2 | `wb-8t` | 8 | 21.61 | 21.29 | 5.36 | 6.58 | 8.76 | 38.56 | 1.78 | 2,599 | 2,627 | -0.0003 |
| 2 | `wb-4t` | 4 | 22.61 | 22.38 | 6.04 | 6.82 | 8.92 | 37.89 | 1.68 | 1,691 | 1,710 | -0.0003 |
| 2 | `wb-1t` | 1 | 36.68 | 36.50 | 16.67 | 10.70 | 8.52 | 36.42 | 0.99 | 740 | 748 | -0.0005 |
| 3 | `wb-8t` | 8 | 21.41 | 21.16 | 5.45 | 6.53 | 8.57 | 39.02 | 1.82 | 2,662 | 2,689 | -0.0003 |
| 3 | `wb-16t` | 16 | 21.34 | 21.03 | 5.56 | 6.44 | 8.42 | 43.62 | 2.04 | 4,248 | 4,288 | -0.0003 |
| 3 | `wb-32t` | 32 | 22.20 | 21.72 | 5.58 | 6.66 | 8.87 | 51.41 | 2.32 | 6,923 | 6,978 | -0.0003 |
| 3 | `wb-1t` | 1 | 37.55 | 37.35 | 16.90 | 10.90 | 8.94 | 37.16 | 0.99 | 740 | 748 | -0.0005 |
| 3 | `wb-4t` | 4 | 24.08 | 23.82 | 6.20 | 6.86 | 10.15 | 39.06 | 1.62 | 1,691 | 1,709 | -0.0003 |

### `video` (`wb` `742,281,059` exp / `1621f77e11af`; `def-32t` `1,170,228,205` exp / `b3e7b0a092ac`; `large_pages = off`)

| Round | Arm | Workers | Wall (s) | Router (s) | Neg (s) | Pre-C6 Late (s) | LCR (s) | CPU (s) | Eff. cores | Peak WS (MiB) | Peak PF (MiB) | Drift (s) |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | `wb-1t` | 1 | 176.01 | 175.78 | 83.52 | 62.51 | 28.63 | 175.16 | 1.00 | 1,567 | 1,616 | -0.0023 |
| 1 | `wb-4t-2g` | 4 | 85.25 | 84.94 | 24.43 | 30.73 | 28.64 | 184.27 | 2.16 | 3,682 | 3,799 | -0.0011 |
| 1 | `wb-8t` | 8 | 72.55 | 72.19 | 16.69 | 25.87 | 28.45 | 196.31 | 2.71 | 6,177 | 6,346 | -0.0010 |
| 1 | `wb-16t` | 16 | 69.78 | 69.21 | 14.46 | 24.60 | 28.96 | 234.28 | 3.36 | 10,545 | 10,772 | -0.0009 |
| 1 | `wb-32t` | 32 | 68.77 | 67.66 | 14.73 | 23.85 | 27.96 | 279.92 | 4.07 | 18,194 | 18,486 | -0.0008 |
| 1 | `def-32t` | 4 | 239.63 | 239.33 | 146.74 | 61.70 | 29.60 | 248.28 | 1.04 | 2,954 | 3,007 | -0.0029 |
| 2 | `def-32t` | 4 | 239.81 | 239.55 | 146.28 | 61.71 | 29.68 | 248.12 | 1.03 | 2,954 | 3,007 | -0.0029 |
| 2 | `wb-32t` | 32 | 68.69 | 67.74 | 15.17 | 23.47 | 27.94 | 278.33 | 4.05 | 18,123 | 18,408 | -0.0008 |
| 2 | `wb-16t` | 16 | 68.57 | 68.04 | 14.28 | 24.80 | 27.85 | 234.09 | 3.41 | 10,410 | 10,635 | -0.0008 |
| 2 | `wb-8t` | 8 | 72.75 | 72.38 | 16.95 | 26.02 | 28.26 | 196.20 | 2.70 | 6,313 | 6,491 | -0.0009 |
| 2 | `wb-4t-2g` | 4 | 83.73 | 83.44 | 24.40 | 29.57 | 28.22 | 181.72 | 2.17 | 3,682 | 3,799 | -0.0010 |
| 2 | `wb-1t` | 1 | 176.73 | 176.51 | 83.66 | 62.89 | 28.80 | 175.89 | 1.00 | 1,567 | 1,616 | -0.0022 |
| 3 | `wb-8t` | 8 | 71.70 | 71.30 | 16.09 | 25.68 | 28.42 | 189.66 | 2.65 | 6,171 | 6,340 | -0.0009 |
| 3 | `wb-16t` | 16 | 67.59 | 66.89 | 14.18 | 23.50 | 28.04 | 220.05 | 3.26 | 10,290 | 10,513 | -0.0009 |
| 3 | `wb-32t` | 32 | 68.24 | 67.34 | 14.42 | 23.61 | 28.17 | 271.28 | 3.98 | 18,127 | 18,410 | -0.0009 |
| 3 | `def-32t` | 4 | 240.72 | 240.46 | 147.79 | 62.33 | 29.63 | 249.38 | 1.04 | 2,954 | 3,007 | -0.0031 |
| 3 | `wb-1t` | 1 | 178.23 | 178.01 | 84.24 | 64.48 | 28.13 | 177.31 | 0.99 | 1,569 | 1,616 | -0.0023 |
| 3 | `wb-4t-2g` | 4 | 83.42 | 83.12 | 24.19 | 29.68 | 28.22 | 181.05 | 2.17 | 3,682 | 3,799 | -0.0011 |
