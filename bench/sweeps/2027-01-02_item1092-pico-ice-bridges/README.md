# Plan Item 1092 — Four-Layer `pico-ice` Pour Bridges at Full Budget (2027-01-02)

Full-budget evaluation of `plan_pour_island_bridges` (wired behind opt-in `--pour-bridges`) on the public four-layer `pico-ice` Rev3 board (`F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu`) with its companion `.kicad_pro` design rules and live **KiCad `10.0.9`** (`kicad-cli` + `pcbnew`) zone refill and fail-closed DRC verification.

Raw sanitized telemetry for all four full-budget trials, input SHA-256 verification, before/after pad-island accounting, and typed KiCad `10.0.9` DRC diffs: [summary.json](summary.json).

> **Shared-host note (no wall-clock speed claims):** All runs were executed on a shared macOS Apple Silicon host (`--parallel 4` build cap). This record verifies deterministic routed/open counts, `1t == 4t` `.ses` and `.kicad_pcb` SHA-256 byte-identity, live KiCad `10.0.9` zone refill, fail-closed DRC completeness (errors + warnings, reporting-cap checks), and per-island pad accounting. No wall-clock timing or speed claims are made.

---

## 1. Executive Summary

- **Routing defaults unchanged:** `--pour-bridges` is strictly opt-in (default `off`). Default routes and all `[golden]` sessions remain byte-identical.
- **Exact `1t == 4t` determinism verified for both settings:**
  - **Without `--pour-bridges` (`1t` and `4t`):** identical `.ses` SHA-256 (`a36b1e798960952b568da2e92a6bd6faef78d49959d63209228dee8581dd001b`) and identical `.kicad_pcb` SHA-256 (`4dac6329019af11ce343d2b08557943609b670c23cdee2e95d45ebf2b7ccdeaa`).
  - **With `--pour-bridges` (`1t` and `4t`):** identical `.ses` SHA-256 (`a36b1e798960952b568da2e92a6bd6faef78d49959d63209228dee8581dd001b`) and identical `.kicad_pcb` SHA-256 (`4dac6329019af11ce343d2b08557943609b670c23cdee2e95d45ebf2b7ccdeaa`).
- **Zero connections lost and zero new KiCad `10.0.9` DRC violations (errors or warnings):**
  - Stripped `pico-ice` baseline: `313` ratsnest connections, `2` pre-existing errors (`footprint_type_mismatch`), `118` pre-existing warnings (`lib_footprint_issues: 101`, `silk_over_copper: 13`, `silk_edge_clearance: 4`).
  - All 4 trials: **`295/313`** routed after KiCad `10.0.9` refill (`96` pre-refill opens -> `18` post-refill opens: `13` signal + `5` pour-net opens), **`0` new DRC errors**, **`0` new DRC warnings**, **`0` reporting-cap hits** (`complete=true`, `verdict=clean`).
  - Input board integrity verified before and after all trials (`inputs_unchanged=true`).
- **Exact pad-island accounting across all four poured nets (`GND`, `VDC`, `+3V3`, `VBUS`):**
  - `GND` (`In1.Cu`, `95` pads, `884.75 mm²`, `2` outlines): **`1` connected pad island (`0` opens)**; `In1.Cu` stays **100% track-free (`0` tracks)**.
  - `VDC` (`In2.Cu`, `8` pads, `112.69 mm²`, `1` outline): **`1` connected pad island (`0` opens)**.
  - `+3V3` (`In2.Cu`, `46` pads, `406.44 mm²`, `11` outlines): **`4` pad islands (`3` opens)** — every open island has an explicit geometric blocker (`/ICE_38`, `/ICE_6`, `GND` copper/antipads).
  - `VBUS` (`In2.Cu`, `9` pads, `2` split zones = `20.47 mm²` + `2.82 mm²`, `4` outlines): **`3` pad islands (`2` opens)** — both open islands are blocked by foreign pours on `In2.Cu` (`+3V3`/`VDC`) and dense `/+3V3_STDBY` routing on outer layers.
- **Two real 4-layer engineering bugs uncovered and fixed in `src/pour_island_bridge.cpp`:**
  1. **`clear_of_fills` over-margin antipad bug:** Checking post-refill foreign zones against `clearance + opt.clearance_margin_um` (`+10 um`) falsely rejected every through-via piercing a 4-layer `GND` plane (`In1.Cu`), because KiCad refills antipads to exact rule clearance. Fixed to check exact rule clearance with polygonal chord tolerance (`2.0 um`) while live KiCad `10.0.9` DRC enforces exact DRC cleanliness.
  2. **Foreign reference-plane slotting guard (`wire_clear_of_foreign_fills`):** Without checking bridge wires against *pre-refill* foreign fills, `plan_pour_island_bridges` bridged `4/5` open pour connections (`+3V3`: `4 -> 1` islands, `VBUS`: `3 -> 2` islands; `295/313 -> 299/313`, `0` KiCad DRC errors) by routing `4` straight `0`-via segments (`2.34–9.12 mm`) straight across `In1.Cu`, carving **`8.37 mm²`** of slots out of the `GND` reference plane (`884.75 -> 876.38 mm²`). Checking `wire_clear_of_foreign_fills` against the pre-bridge refilled copper before refill keeps `In1.Cu` `GND` 100% unslotted and proves that closing the remaining `5` pour opens on `F.Cu`/`B.Cu`/`In2.Cu` legally requires multi-segment (dogleg/A*) routing rather than straight two-point segments.

---

## 2. Provenance, Inputs & Configuration

| Field | Value |
|---|---|
| **Base Commit** | `cc7cdce8fad4ddb34684054ab7da03299c839f65` (`origin/main`) |
| **Branch** | `item-1092-pico-ice-bridges` |
| **KiCad CLI / `pcbnew`** | `10.0.9` / `10.0.9` (exported with KiCad's bundled Python; `(host_version "10.0.9")` verified in DSN) |
| **Upstream Board** | `tinyvision-ai-inc/pico-ice` (`Board/Rev3/pico-ice.kicad_pcb` + `.kicad_pro`), commit `00e13360969d01fbb9663e4ea17f723c1a8e8400`, licence **`MIT`** |
| **Upstream `pico-ice.kicad_pcb` SHA-256** | `71471afa7c6aea83338bfd1e36d463f3a8efba5c6cce07795d70bea1a53675b8` |
| **Upstream `pico-ice.kicad_pro` SHA-256** | `81c42e8aa62c3293eaa01c4ec3ba159b1d25187d2fff7c8affd768d9109e8370` |
| **Stripped `prepared/pico-ice.kicad_pcb` SHA-256** | `620838c743902d3721fa5f16ef15561d6a3970566acc435438ebeb02a3252bfc` |
| **Prepared `prepared/pico-ice.dsn` SHA-256** | `a78e426f3b9e906f97af195c416e8db886c0fb21865513fe026c37b54f1d948a` |
| **Clearance Rules (from `.kicad_pro`)** | `--edge-clearance-um 635.0 --min-clearance-um 127.0 --hole-clearance-um 254.0 --hole-to-hole-um 254.0` |
| **Split-Plane Assignment** | `--plane GND:In1.Cu,+3V3:In2.Cu,VBUS:In2.Cu,VDC:In2.Cu` |
| **Plane Via Sharing** | `--plane-share 2500` |
| **Routing Budget** | Full default budget (`20` iterations, rip-up repair + cleanup + detour + pull-tight enabled) |
| **Output Filenames** | Identical basename (`pico-ice.ses`, `pico-ice.kicad_pcb`) inside each trial directory |

### Commands Executed

```sh
# 1. Strip tracks/vias/zones and export DSN with KiCad 10.0.9 bundled Python:
kicad-python3 tools/kicad_roundtrip.py prepare pico-ice.kicad_pcb prepared/

# 2. Without pour bridges (threads T in {1, 4}):
hyperroute \
  --input prepared/pico-ice.dsn --output without_bridges_${T}t/pico-ice.ses \
  --pcb-in prepared/pico-ice.kicad_pcb --pcb-out without_bridges_${T}t/pico-ice.kicad_pcb \
  --report without_bridges_${T}t/report.json \
  --edge-clearance-um 635.0 --min-clearance-um 127.0 --hole-clearance-um 254.0 --hole-to-hole-um 254.0 \
  --plane GND:In1.Cu,+3V3:In2.Cu,VBUS:In2.Cu,VDC:In2.Cu --plane-share 2500 --threads ${T}

# 3. With pour bridges (threads T in {1, 4}):
hyperroute \
  --input prepared/pico-ice.dsn --output with_bridges_${T}t/pico-ice.ses \
  --pcb-in prepared/pico-ice.kicad_pcb --pcb-out with_bridges_${T}t/pico-ice.kicad_pcb \
  --report with_bridges_${T}t/report.json \
  --edge-clearance-um 635.0 --min-clearance-um 127.0 --hole-clearance-um 254.0 --hole-to-hole-um 254.0 \
  --plane GND:In1.Cu,+3V3:In2.Cu,VBUS:In2.Cu,VDC:In2.Cu --plane-share 2500 --pour-bridges --threads ${T}

# 4. Live KiCad 10.0.9 refill + fail-closed DRC on a fresh copy of every trial output:
kicad-cli pcb drc --refill-zones --save-board --all-track-errors --severity-all \
  --format json --units mm --output drc_post_refill.json refilled.kicad_pcb
```

---

## 3. Full-Budget Four-Trial Comparison (`without` vs `with` Bridges, `1t` vs `4t`)

| Trial | Threads | Bridges Flag | Router Conns | Expansions | KiCad Opens (`pre -> post` refill) | KiCad Routed | Tracks (`F / In1 / In2 / B`) | Vias | New DRC (`err / warn`) | DRC Complete | `.ses` SHA-256 (16-hex) | `.kicad_pcb` SHA-256 (16-hex) |
|---|---:|---|---:|---:|---:|---:|---|---:|---:|---|---|---|
| `without_bridges_1t` | `1` | off | `286/305` | `109,102,864` | `96 -> 18` | `295/313` | `621 / 0 / 210 / 498` | `241` | `0 / 0` | `true` (`clean`) | `a36b1e798960952b` | `4dac6329019af11c` |
| `without_bridges_4t` | `4` | off | `286/305` | `109,102,864` | `96 -> 18` | `295/313` | `621 / 0 / 210 / 498` | `241` | `0 / 0` | `true` (`clean`) | `a36b1e798960952b` | `4dac6329019af11c` |
| `with_bridges_1t` | `1` | `--pour-bridges` | `286/305` | `109,102,864` | `96 -> 18` | `295/313` | `621 / 0 / 210 / 498` | `241` | `0 / 0` | `true` (`clean`) | `a36b1e798960952b` | `4dac6329019af11c` |
| `with_bridges_4t` | `4` | `--pour-bridges` | `286/305` | `109,102,864` | `96 -> 18` | `295/313` | `621 / 0 / 210 / 498` | `241` | `0 / 0` | `true` (`clean`) | `a36b1e798960952b` | `4dac6329019af11c` |

- **Determinism check:** `1t == 4t` exact SHA-256 match on both `.ses` and `.kicad_pcb` for both `without_bridges` and `with_bridges`.
- **DRC diff vs stripped baseline (`2` errors, `118` warnings):** all four trials report exact `2` errors (`footprint_type_mismatch: 2`) and `118` warnings (`lib_footprint_issues: 101`, `silk_over_copper: 13`, `silk_edge_clearance: 4`), **`0` new errors**, **`0` new warnings**, and **`0` capped types** (max listed type count `101 < 199`; unconnected `18 < 499`).

---

## 4. Before-vs-After KiCad `10.0.9` Refill Zone & Pad-Island Accounting

### 4A. Filled Zones (`pcbnew 10.0.9` Refill)

| Zone Name | Net | Layer | Outlines | Filled Area (`mm²`) | Pad Islands (`before -> after`) | Connections Lost |
|---|---|---|---:|---:|---:|---:|
| `hyperroute_whole_GND` | `GND` | `In1.Cu` | `2` | `884.750` | `1 -> 1` (`95` pads) | `0` |
| `hyperroute_split_+3V3` | `+3V3` | `In2.Cu` | `11` | `406.441` | `4 -> 4` (`46` pads) | `0` |
| `hyperroute_split_VBUS` (primary) | `VBUS` | `In2.Cu` | `3` | `20.470` | `3 -> 3` (`9` pads total across both `VBUS` zones) | `0` |
| `hyperroute_split_VBUS` (secondary) | `VBUS` | `In2.Cu` | `1` | `2.824` | *(counted in `VBUS` above)* | `0` |
| `hyperroute_split_VDC` | `VDC` | `In2.Cu` | `1` | `112.690` | `1 -> 1` (`8` pads) | `0` |

### 4B. Explicit Accounting for Every Remaining Open Pour Connection (`5` Total)

All `5` open pour-net connections reported by KiCad `10.0.9` (`3` on `+3V3`, `2` on `VBUS`) match the `5` disconnected non-primary pad islands computed by `plan_pour_island_bridges` after KiCad `10.0.9` refill:

| # | Net | Disconnected Island Pads | Fills | Primary Island Representative Pads | KiCad `10.0.9` Unconnected Pair | Status / Exact Geometric & DRC Reason |
|---:|---|---|---:|---|---|---|
| 1 | `+3V3` | `R16-2`, `C16-1`, `U3-22` (`3` pads) | `2` | `R14-2`, `C22-1`, ..., `U4-1` (`21` pads) | `Zone 'hyperroute_split_+3V3'` split on `In2.Cu` | **Stays open (no legal straight bridge):** `In1.Cu` forbidden (`GND` reference plane); straight candidates on `F.Cu`/`In2.Cu`/`B.Cu` blocked (`clearance 0 um < 137 um between +3V3 and /ICE_38`). |
| 2 | `+3V3` | `C17-1`, `U3-33` (`2` pads) | `1` | `R14-2`, ..., `U4-1` (`21` pads) | `Pad 42 [+3V3] of U3 on F.Cu <-> Pad 33 [+3V3] of U3 on F.Cu` | **Stays open (no legal straight bridge):** `In1.Cu` forbidden (`GND` reference plane); straight candidates on `F.Cu`/`In2.Cu`/`B.Cu` blocked (`clearance 45.8971 um < 137 um between +3V3 and /ICE_6`). |
| 3 | `+3V3` | `C12-1`, `C19-1`, `C11-1`, `C18-1`, `C15-1`, `C10-1`, `SJ5-1`, `J3-33`, `J3-34`, `J3-35`, `U3-1`, `U3-10`, `U3-42`, `U3-43`, `U3-44`, `U3-48`, `U3-49`, `R3-1`, `C8-1`, `U2-8` (`20` pads) | `6` | `R14-2`, ..., `U4-1` (`21` pads) | `Pad 1 [+3V3] of SJ5 on F.Cu <-> Pad 1 [+3V3] of U4 on B.Cu` | **Stays open (no legal straight bridge):** `In1.Cu` forbidden (`GND` reference plane); straight candidates on `F.Cu`/`In2.Cu`/`B.Cu` blocked (`clearance 0 um < 137 um between +3V3 and GND`). |
| 4 | `VBUS` | `C9-1`, `U4-4`, `D6-1`, `SJ2-1` (`4` pads) | `2` | `PTC1-1`, `C3-1`, `J3-39` (`3` pads) | `Pad 1 [VBUS] of SJ2 on B.Cu <-> Pad 4 [VBUS] of U1 on B.Cu` | **Stays open (no legal straight bridge):** `In1.Cu` forbidden (`GND` plane); `In2.Cu` wire would cut foreign `+3V3`/`VDC` copper pours; outer-layer straight segments blocked by `/+3V3_STDBY` (`0 um < 137 um`). |
| 5 | `VBUS` | `C7-1`, `U1-4` (`2` pads) | `1` | `PTC1-1`, `C3-1`, `J3-39` (`3` pads) | `Via [VBUS] on F.Cu - B.Cu <-> Pad 1 [VBUS] of C3 on F.Cu` | **Stays open (no legal straight bridge):** `In1.Cu` forbidden (`GND` plane); `In2.Cu` wire would cut foreign `+3V3`/`VDC` copper pours; outer-layer straight segments blocked by `/+3V3_STDBY` (`0 um < 137 um`). |

*(The remaining `13` KiCad opens are non-pour signal nets: `/ICE_18: 2`, `/ICE_35_G0: 2`, `+1V2: 2`, `/ICE_DONE_ADC0: 1`, `/ICE_SO: 1`, `/ICE_23: 1`, `/ICE_27: 1`, `/ADC3: 1`, `/ICE_11: 1`, `/XOUT: 1`.)*

---

## 5. Diagnostic Counterfactual & Follow-Up Implication

Before adding the pre-refill `wire_clear_of_foreign_fills` guard, straight `0`-via bridge segments placed on `In1.Cu` between existing power vias connected `4/5` open pour connections (`+3V3`: `4 -> 1` islands; `VBUS`: `3 -> 2` islands; KiCad routed `295/313 -> 299/313`, `.ses` SHA-256 `aab8b5fb1c48c493...`, `0` new KiCad DRC errors or warnings) — **but** carved `4` slots (`2.34 mm`, `4.48 mm`, `5.64 mm`, `9.12 mm`; `-8.37 mm²` copper area, `884.75 -> 876.38 mm²`) straight through the `In1.Cu` `GND` reference plane.

Because `wire_clear_of_foreign_fills` now rejects any bridge wire that cuts an existing foreign copper pour, `In1.Cu` remains 100% intact. Closing the `5` remaining `pico-ice` pour opens without slotting `In1.Cu` requires a future multi-segment (dogleg / A*) bridge pathfinder on `F.Cu`/`B.Cu` (or `In2.Cu` corridor rerouting) rather than straight two-point segments.
