# Copperweft source update, 29 December 2026

This note updates the [22 December 2026 Copperweft study](../copperweft-2026-12-22/NOTES.md)
(which audited `v0.6.0` at `3b146f32cbdb6fd0ed75cc75e2826c0b3a197806` and produced Phase AO items `318`–`320`, all now done).
Between `v0.6.0` and current `HEAD` (`b277da9462c5bd59667ff48e1299f17993e86502`, 2026-12-29 14:48:44 UTC),
`tdaira/copperweft` landed **13 commits** across three releases (`v0.6.1`, `v0.7.0`, `v0.7.1`) plus one post-`v0.7.1` merge (`#92`).
The autorouter, placer, zone-fill engine, geometry kernel and ERC implementation did not change in source;
the evolution focused on KiCad 10 import, dual-limit project-vs-fabrication DRC reconciliation, cached-fill thermal-spoke estimation,
large-schematic zoom overview LOD, manual silkscreen reference positioning with two-phase assembly reservation,
Windows AI CLI and per-request attachment staging, CJK typography, and FDTD late power-drift diagnostics.

We deduplicated every change against HyperRoute's 700-item plan baseline (`merge-train-28`, items `1`–`700`,
including Phase AO `318`–`320`, Phase BW `598`–`619`, Phase BX `620`–`634`/`641`, Phase BY `635`–`640`,
Phase BZ `642`–`647`, and Phase CA `648`–`700`) and verified HyperRoute's current C++ implementation directly.
We identify **four genuinely new, unplanned, brand-free engineering gaps** recorded in
[proposed_plan_items.json](proposed_plan_items.json).

## Sources, runs and verification method

Two neutral Parallel CLI `ultra` deep-research runs (naming neither HyperRoute nor its author) were executed on 2026-12-29 and stored verbatim with LF line endings:

| File | Parallel Run ID / Role | Bytes | Lines | SHA-256 |
|---|---|---:|---:|---|
| [PROMPT-01.txt](PROMPT-01.txt) | Run 1 prompt (architecture, releases, routing/placement/silk, DRC/geometry, persistence) | 2,656 | 10 | `693d9cfee8808a2dc5f8abc3ddb9bdbaf83a3879aab522af891ef7a0028cda7b` |
| [REPORT-01.md](REPORT-01.md) | `trun_a9856c03704240289aaef535284c5251` (`ultra`) | 30,399 | 169 | `4710049576f7ae4ee2302626e2bdd71ffc412fa8633b86da18919d77a389388c` |
| [PROMPT-02.txt](PROMPT-02.txt) | Run 2 prompt (AI/CLI, GUI/UX, KiCad interchange, verification, FDTD/SI/PI, licensing) | 3,374 | 12 | `49756cf12a263c1e6b346d77307e515cdffe2069b76bca5f40c406b86dcdb623` |
| [REPORT-02.md](REPORT-02.md) | `trun_a9856c0370424028b6c4a314c4847743` (`ultra`) | 32,571 | 151 | `70634e121fb04ceb3880d3161f95461c5918fc3d72dc93999d6d85c0f054906a` |

Every technical claim below was checked directly against the GitHub API and raw source files of
[`tdaira/copperweft`](https://github.com/tdaira/copperweft/tree/b277da9462c5bd59667ff48e1299f17993e86502) at `HEAD` = `b277da9462c5bd59667ff48e1299f17993e86502`
and the compare range [`3b146f32...b277da94`](https://github.com/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502).
We read source as text only: **we copied no code, boards, libraries, fonts or assets**, and did not clone, build or execute Copperweft.
Author-reported test/corpus counts (from PR comments and release notes) are explicitly labelled as author reports rather than independently reproduced measurements.

## Baseline vs current HEAD

| Property | Prior audit (2026-12-22) | Current audit (2026-12-29) |
|---|---|---|
| Release tag | `v0.6.0` (2026-12-21) | `v0.7.1` (2026-12-29 05:11:43 UTC) + 1 post-tag merge (`#92`) |
| Exact commit SHA | `3b146f32cbdb6fd0ed75cc75e2826c0b3a197806` | `b277da9462c5bd59667ff48e1299f17993e86502` (2026-12-29 14:48:44 UTC) |
| Commits ahead | — | 13 mainline commits, 103 file records touched (`#69`, `#80`–`#82`, `#84`–`#92`) |
| Open issues / PRs | 0 open issues, 3 open PRs (`#69`, `#71`, `#80`) | 0 open issues, 0 open PRs (`#71` closed unmerged; `#83` closed by `#86`) |
| Workspace crates | 19 crates under `crates/` + `xtask` | Unchanged: 19 crates under `crates/` + `xtask` (`0.7.1`) |
| Project format version | `FORMAT_VERSION = 3` (reads 1–3) | `FORMAT_VERSION = 4` (reads 1–4; conditional write down to lowest needed version) |

## Complete delta since `v0.6.0` (`3b146f32` -> `b277da94`)

### 1. Commit and PR timeline

| UTC date | Commit | PR / Tag | Verified change |
|---|---|---|---|
| 2026-12-22 | `0e555d6202` | `#80` | Unsaved-work close/quit confirmations (`confirm.rs`, macOS `applicationShouldTerminate:` in `quit.rs`), AI-revert confirmation, schematic-owned component delete guard on layout page, single-undo compound delete, tool track-width sync on external rule reload (`layout.rs`), canvas-hint click-through exclusion (`chrome.rs`), Claude Code `--model opus`, and 3D thermal-via-as-header-pin fix (`copperweft-solid/src/parts.rs`). |
| 2026-12-23 | `5e6e847e2a` | `#69` | Linux CJK font fallback via `fc-match` with language verification and lower-16-bit variable-font face-index masking (`crates/copperweft-app/src/lang.rs`). |
| 2026-12-23 | `55b8b20bba` | `#81` | Native Windows AI CLI discovery (`ai_program.rs`: PATH + installer/npm paths, direct `.exe` behind `.cmd`, Unix executable-bit check, extended `\\?\UNC\` path normalization), per-run temporary system-prompt file (`--append-system-prompt-file` avoiding Windows 32,767-char `os error 206`), PowerShell + Bash tool allowlists, and Codex `windows.sandbox=unelevated` (with documented weaker network isolation). |
| 2026-12-23 | `ff2c7a5199` | `#82` / `v0.6.1` | Workspace version bump to `0.6.1` (released 02:17:18 UTC). |
| 2026-12-23 | — | `#71` (closed unmerged) | Contributor Linux Nix flake declined due to maintainer capacity (no source defect cited). |
| 2026-12-24 | `2a19a01fec` | `#84` | Per-request AI reference attachments (`ai/attachments.rs`: PDF/PNG/JPEG/CSV/TXT/MD/JSON, 64 MiB shared draft+queue cap, in-memory byte capture at attach time, `0o700` per-run `TempDir` under symlink-checked `ai-work/`, untrusted-data JSON manifest framing, extension-disjoint drag-and-drop without cursor coordinates). |
| 2026-12-24 | `34f2a0678f` | `#85` | CFF/TrueType glyph-outline optical vertical centering for Japanese UI via `skrifa` (`lang.rs`), tab/hint vertical alignment, plus test-only Noto Sans CJK JP subset font (`crates/copperweft-app/tests/fonts/`). |
| 2026-12-24 | `13c2543cca` | `#86` (closes `#83`) | KiCad 10 board (`20260206`, name-based nets) and schematic (`20260306`) import, hierarchical + repeated child-sheet flattening by UUID instance path with bounded recursion (`256` instances, `32` levels, `64 MiB`, project-directory canonical-path confinement), independent footprint mask/paste openings (`Opening`), per-axis `paste_ratio_ppm`, and project `FORMAT_VERSION = 4`. |
| 2026-12-24 | `ae1bf48487` | `#87` | Large-schematic zoom overview LOD (`< 3.0 px/mm` and `>= 40` symbols in `copperweft-render/src/schematic.rs`), priority-ranked non-overlapping label culling (`Highlight > Selected > Title > Reference > Net`), wire thinning, and `schematic png` full-detail default with `--detail overview` opt-in (`cli.rs`). |
| 2026-12-24 | `a7aa25ec17` | `#88` | Dual-limit KiCad project DRC reconciliation (`kicad_board/preflight.rs`, `copperweft-drc/src/lib.rs`) separating project-rule estimates (`project_drc_errors`, `limit_comparison` with `fabrication_only` delta) from full production checks, plus cached-fill thermal-spoke perimeter-crossing audit (`kicad_board/thermal.rs`). |
| 2026-12-24 | `436c8493b2` | `#89` / `v0.7.0` | Workspace version bump to `0.7.0` (released 02:38:32 UTC). |
| 2026-12-29 | `00213af1ee` | `#90` | Per-component silkscreen reference offsets (`SilkOffset`), compact `0.5 mm` lettering with widened glyph advance (`11` vs `8`), 90° vertical rotation, shared stroke geometry across 2D/3D/Gerber (`copperweft-model/src/silk.rs`), single-undo drag coalescing, offscreen-part culling fix, and two-phase manual-first JLC assembly legend reservation (`copperweft-fab/src/export.rs`). |
| 2026-12-29 | `e3669b268d` | `#91` / `v0.7.1` | Workspace version bump to `0.7.1` (released 05:11:43 UTC). |
| 2026-12-29 | `b277da9462` | `#92` | FDTD late power-drift diagnostic (`fdtd/solver.rs`, `fdtd/solver/radiation.rs`, `fdtd/panel.rs`, `fdtd.rs`, `docs/ai/antenna.md`): snapshots accumulated `accepted`, `flux`, and dielectric `loss` powers once at taper start (`step == g.steps - tail`, `tail = g.steps / 3`) and flags `radiation.provisional` when `power_drift > 0.02` (2%). |

### 2. Core engines unchanged since `v0.6.0`

Direct file-diff verification of `3b146f32...b277da94` confirms **zero Rust source changes** in:
- `crates/copperweft-autoroute/src/` and `tests/` (negotiated grid router, cost model, search, benchmarks),
- `crates/copperweft-place/src/` (placer and simulated annealing),
- `crates/copperweft-zone/src/` (zone fill and island removal),
- `crates/copperweft-geom/src/` and `crates/copperweft-units/src/`,
- `crates/copperweft-circuit/src/` (ERC and schematic wire routing),
- `crates/copperweft-rules/src/` and `crates/copperweft-library/src/`,
- `crates/copperweft-app/src/{propose,local_route,tidy,autoplace,channels}.rs` and `channels/hdi.rs`.

Only `Cargo.toml` version bumps touched those crates.

### 3. Verified technical details of the major additions

1. **FDTD late power drift gating (`#92`, `b277da94`)**:
   - [`fdtd/solver.rs:255-315`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd/solver.rs#L255-L315)
     defines the final cosine taper `tail = g.steps / 3` and, at `step == g.steps - tail` (before recording that step or pushing its port wave sample), takes one `before_taper = Some(m.powers(&g, &waves))` snapshot with zero extra 3D field array allocation.
   - [`fdtd/solver/radiation.rs:78-97,244-379`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd/solver/radiation.rs#L78-L97)
     computes `Powers { incident, accepted, flux, loss }` from the already-accumulated Huygens face DFTs, substrate dielectric slab DFTs, and port wave DFTs, then evaluates
     `power_drift = max(|accepted - early.accepted|, |flux - early.flux|, |loss - early.loss|) / accepted`.
   - `radiation.provisional` is set if `power_balance_error > 0.1`, `flux_error > 0.1`, `power_drift > 0.02` (`POWER_DRIFT_LIMIT`), or the port is provisional. The code notes this is *"a sensitivity check, not a bound on the efficiency error"*.
   - [`fdtd.rs:668-711`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd.rs#L668-L711)
     tests exact boundary sample synchronization (`0..32` in both DFTs; off-by-one shifts drift from `0.03102` to `~0.026`).
   - *Author report (unverified by us):* 20 FDTD tests passed and nine BLE replays kept unchanged spectra/radiation values.

2. **Project-vs-fabrication DRC reconciliation & cached-fill thermal-spoke audit (`#88`, `a7aa25ec`)**:
   - [`kicad_board.rs:23-122`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/kicad_board.rs#L23-L122)
     separates KiCad net-class routing defaults from explicit board minima (`min_track_width`, `min_via_diameter`, `min_resolved_spokes`, etc.), reads `/board/design_settings/rule_severities` (`warning`/`ignore`), and records `LimitDifference` rows whenever the source project allows looser limits than Copperweft's fabrication profile—never relaxing the saved production rules.
   - [`kicad_board/preflight.rs:565-677`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/kicad_board/preflight.rs#L565-L677)
     and [`copperweft-drc/src/lib.rs:191-225,300-331`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-drc/src/lib.rs#L191-L225)
     run `comparison_error_counts()` (returning counts only, never a fabrication report) using `ClearanceComparison { tolerance: 500 nm, hole_gap, board_minimum }`, mapping `0` edge clearance to `1 nm` so edge contact still fails, filtering mapped non-error severities, and emitting `summary.limit_comparison` with `{ constraint, project_limit, fabrication_limit, at_project_limit, at_fabrication_limit, fabrication_only }`.
   - [`kicad_board/thermal.rs:1-89`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/kicad_board/thermal.rs#L1-L89)
     counts thermal-relief spokes on cached KiCad fills before refill by intersecting pad outer edges with same-net, same-layer zone island outer and cutout edges (deduplicating shared vertices and dividing crossing count by 2), skipping `actual == 0` (ambiguous between solid pad and unfilled), and adding `1` per same-layer same-net track with one endpoint inside and one outside the pad.
   - *Author report (unverified by us):* in PR `#88` comment `8016686107`, 48 of 64 inputs matched `kicad-cli 10.0.5 pcb drc --all-track-errors` per-rule counts and 49 boards matched 216 unconnected items (15 rejected by preflight); exclusions, `.kicad_dru` custom rules, and arbitrary thermal topologies remain unsupported.

3. **KiCad 10 import, hierarchical flattening, independent apertures, and format 4 (`#86`, `13c2543c`)**:
   - [`copperweft-io-kicad/src/board.rs`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/src/board.rs#L1-L115)
     adds KiCad 10 (`20260206`) name-based net resolution (`Nets::Names`) alongside KiCad 9 (`20241229`) numeric codes (`Nets::Codes`).
   - [`copperweft-io-kicad/src/schematic.rs:124-340`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/src/schematic.rs#L124-L340)
     accepts KiCad 9 (`20250114`) and 10 (`20260306`), walks child sheets via full UUID instance paths, enforces canonical project-directory confinement (`full.starts_with(base)`), rejects cycles and excessive hierarchies (`>= 256` sheet instances, `> 32` nesting levels, `> 64 MiB` total child bytes), and flattens sheets into named blocks while deriving connectivity solely from the PCB netlist.
   - [`copperweft-io-kicad/src/board/graphics.rs:1-60`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/src/board/graphics.rs#L1-L60),
     [`copperweft-model/src/footprint.rs:68-89`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/footprint.rs#L68-L89),
     and [`copperweft-model/src/pad.rs:218-224,358-405`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/pad.rs#L218-L224)
     add standalone `Opening` polygons (mask/paste) and per-axis integer `paste_ratio_ppm` (`-499_999..=1_000_000`).
   - [`copperweft-project/src/lib.rs:74,552-570`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-project/src/lib.rs#L552-L570)
     bumps `FORMAT_VERSION = 4` conditionally (`needs_v4` only when openings or `paste_ratio_ppm` are present). Note: `silk_offset` alone does **not** trigger `needs_v4`, so older versions can open and silently drop `silk_offset` on save (documented in `v0.7.1` release notes). Also `DESIGN.md` was not updated and still states only format 1 exists.

4. **Large-schematic overview LOD (`#87`, `ae1bf484`)**:
   - [`copperweft-render/src/schematic.rs:172-409`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-render/src/schematic.rs#L172-L409)
     enables `overview = !style.full_detail && scale < 3.0 && schematic.symbols.len() >= 40`:
     suppresses symbol pin labels and component values, thins non-highlighted wires to `1.0 px`, keeps hit-testing and unconnected `×` markers intact, and runs greedy 2D AABB occlusion culling sorted by explicit `Priority::{Highlight, Selected, Title, Reference, Net}` without moving any label off its pin/symbol.
   - [`cli.rs:483-500`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/cli.rs#L483-L500)
     keeps `schematic png` at `full_detail = true` by default and adds `--detail overview` to match the interactive canvas.

5. **Per-component silkscreen positioning & two-phase assembly reservation (`#90`, `00213af1`)**:
   - [`copperweft-model/src/silk.rs:133-222`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/silk.rs#L133-L222)
     moves stroke text from `copperweft-fab` into `copperweft-model` so 2D render (`copperweft-render/src/lib.rs:682-765`), 3D solid (`copperweft-solid/src/board.rs:331-352`), and Gerber export (`copperweft-fab/src/export.rs:155-295`) share identical polylines.
   - `SilkOffset` supports board-axis `delta`, `compact` (`500_000 nm` = `0.5 mm`, widening character advance from `8` to `11` on the 6×10 glyph cell so `0.12 mm` strokes stay separated), and `vertical` (90° rotation around text centre).
   - [`inspector.rs:218-295`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/inspector.rs#L218-L295)
     keeps in-progress drags in egui temp data so one drag commits one `Change::SetSilkOffset` undo entry; `copperweft-render/src/lib.rs:685` bypasses component AABB culling when `silk_offset.is_some()` so offscreen parts with manual labels reaching into view still draw.
   - [`copperweft-fab/src/export.rs:198-291`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-fab/src/export.rs#L198-L291)
     reserves all fitting manual positions into `obstacles` (inflated by `0.15 mm`) *before* placing automatic 4-side candidates in JLC assembly mode; invalid manual positions fall back to automatic placement or explicit omission logging.

6. **AI CLI Windows support, per-request attachments, and UI safety (`#69`, `#80`, `#81`, `#84`, `#85`)**:
   - No MCP server exists in Copperweft; external assistants (Claude Code `--model opus`, Codex CLI `codex exec`, or `COPPERWEFT_AI_COMMAND`) call `copperweft-app do <project.cwft> ...` returning JSON.
   - [`ai_program.rs:1-130`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/ai_program.rs#L1-L130)
     resolves executables outside PATH on Windows, follows npm `.cmd` wrappers to their underlying `.exe` (so stopping kills the real process), checks Unix `+x` bits, normalizes `\\?\UNC\` paths, and writes long system prompts to per-run temp files (`--append-system-prompt-file`).
   - [`ai/attachments.rs:1-178`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/ai/attachments.rs#L1-L178)
     snapshots bytes in memory at drop/pick time (64 MiB shared draft+queue cap), rejects symlinked `ai-work`, creates `0o700` per-run `TempDir`, emits a JSON manifest explicitly instructing the model to treat names and contents as untrusted data, and partitions dropped files by disjoint extensions (`.kicad_sym`/`.kicad_mod` vs reference docs) without requiring drop coordinates.
   - [`copperweft-solid/src/parts.rs:185-208`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-solid/src/parts.rs#L185-L208)
     filters same-name through-hole pads located inside an SMD pad's bounds (`is_thermal_via`) so QFN exposed-pad thermal vias do not render as pin-header bodies.

## Updated licensing audit (`b277da94`)

Direct inspection of [`LICENSING.md`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/LICENSING.md),
root [`Cargo.toml`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/Cargo.toml),
[`xtask/Cargo.toml`](https://github.com/tdaira/copperweft/blob/b277da9462c5bd59667ff48e1299f17993e86502/xtask/Cargo.toml),
and all 19 crate manifests under `crates/` confirms **the two-layer licence boundary is unchanged since `v0.6.0`**:

| Layer | Packages at `b277da94` | Declared `Cargo.toml` licence |
|---|---|---|
| Application | `copperweft-app` (`0.7.1`) | `GPL-3.0-or-later` |
| Reusable libraries (18 crates) | `copperweft-{autoroute,circuit,drc,edit,fab,geom,i18n,io-kicad,library,model,place,project,render,rules,solid,units,view,zone}` (`0.7.1`) | `MIT OR Apache-2.0` |
| Build invariant tool | `xtask` (`publish = false`, zero external deps) | `MIT OR Apache-2.0` |

**Licence delta since `v0.6.0`:** `LICENSING.md` (`+6/-2`) adds disclosure for the test-only Noto Sans CJK JP subset font (`crates/copperweft-app/tests/fonts/JapaneseTest.otf`, SIL OFL-1.1, embedded only in test binaries, PR `#85`). `copperweft-app/Cargo.toml` adds direct dependency edges to `tempfile`, `skrifa`, and macOS `objc2`/`objc2-app-kit` (all already resolved in `Cargo.lock` under permissive licences checked by `cargo deny check licenses`). No code, font, board, or asset is copied into HyperRoute.

## Verification of Parallel CLI reports (`REPORT-01.md` and `REPORT-02.md`)

Both `ultra` reports were audited line by line against GitHub primary sources at `b277da94`:

| Report section | Verification status against `b277da94` primary sources |
|---|---|
| `REPORT-01` timeline & crate diff (13 commits, 103 file records, 19 crates, `#71` unmerged) | **Confirmed** via `gh api compare/3b146f32...b277da94` and crate manifests. |
| `REPORT-01` stability of autoroute, place, zone, geom, circuit, channels/HDI | **Confirmed**; only `Cargo.toml` version bumps touched those crates. |
| `REPORT-01` Format 4 vs `silk_offset` silent downgrade & stale `DESIGN.md` | **Confirmed** in `copperweft-project/src/lib.rs:552-570` and `v0.7.1` release notes. |
| `REPORT-01` / `REPORT-02` PR `#88` 48-project KiCad 10.0.5 DRC parity and `#86` 3,516 pin matches | **Confirmed as author-reported measurements** (PR `#88` comment `8016686107` and PR `#86` body); not independently reproduced. |
| `REPORT-02` AI subprocess CLI vs absent MCP server, Windows `ai_program.rs`, `unelevated` sandbox caveat, `attachments.rs` 64 MiB cap | **Confirmed** in `ai.rs`, `ai_program.rs`, `ai/attachments.rs`, and `README.md`. |
| `REPORT-02` PR `#92` FDTD `power_drift` (2% limit), `power_balance_error` (10%), `flux_error` (10%), snapshot timing | **Confirmed** in `fdtd/solver.rs:255-315`, `fdtd/solver/radiation.rs:78-97,301-379`, and `fdtd.rs:668-711`. |
| `REPORT-02` PR `#87` schematic overview LOD (`< 3.0 px/mm`, `>= 40` symbols, full-detail PNG default) | **Confirmed** in `copperweft-render/src/schematic.rs:172-409` and `cli.rs:483-500`. |
| `REPORT-02` PR `#90` `SilkOffset` shared geometry, compact advance, and two-phase JLC manual-first reservation | **Confirmed** in `copperweft-model/src/silk.rs`, `copperweft-fab/src/export.rs:198-291`, and `copperweft-solid/src/board.rs:331-352`. |
| `REPORT-02` external MCP references (Seeed KiCad MCP, Altium 365 MCP) | **Unverified background context** outside `tdaira/copperweft`; not used for any HyperRoute decision. |

## Comparison against HyperRoute's 700-item baseline (`1`–`700`)

| Copperweft feature / change (`3b146f32` -> `b277da94`) | Status vs HyperRoute `1`–`700` | Mapping & evidence |
|---|---|---|
| FDTD late-window DFT power-drift gate (`accepted`, `flux`, dielectric `loss` snapshot at taper start, `power_drift > 2%` provisional flag; `#92`) | **New Gap** | Items `540`/`543` (`src/fdtd_port.cpp`, `src/fdtd_radiation.cpp`) check port silence, global residual energy, and end-of-run flux/budget error with caller-supplied `losses_w`; neither integrates volumetric dielectric loss in the Huygens pass nor checks zero-copy tail-boundary DFT power drift per frequency bin. Item `541` runs a separate longer replay; `559` checks mesh refinement/passivity. -> **Candidate 1 (`fdtd-late-power-drift-gate`)**. |
| Dual-limit project-vs-fabrication DRC attribution (`at_project_limit`, `fabrication_only`) + KiCad-free cached-fill thermal-spoke counter (`starved_thermal`; `#88`) | **New Gap** | Items `108` (verifier vs KiCad clearance), `173` (routing tier escalation), `325` (stale zone intrusion), `329`/`331`/`373`/`414` (fab profile limits & saved-vs-refilled KiCad DRC), `425` (binary thermal contact only in `src/zone_refill_preview.cpp:118-138`), `440` (scalar rule comparison), `598`/`608` do not count cached-fill thermal spokes against `min_resolved_spokes` without KiCad or emit a per-constraint `project_limit` vs `fabrication_only` violation attribution table. -> **Candidate 2 (`dual-limit-drc-thermal-spoke-audit`)**. |
| Scale-adaptive large-schematic overview LOD & priority-ordered non-overlapping label decluttering with full-detail PNG default (`#87`) | **New Gap** | `src/gui_schematic_view.cpp:178-196` (item `419`) renders all strokes and text labels unconditionally at every zoom scale; `421` dims non-focused copper/strokes without label occlusion culling; `450` is a static collision audit; `454` compares full-detail renders; `657` covers harnesses/variants/live ERC. -> **Candidate 3 (`schematic-overview-lod-declutter`)**. |
| Per-component manual silkscreen overrides with compact-glyph advance widening, drag-undo coalescing, offscreen-owner culling fix, and two-phase manual-first assembly legend reservation (`#90`) | **New Gap** | Item `337` (`src/designator_placement.cpp`) places designators automatically at fixed board text size and skips locked references; `450` is read-only; `655` streams live mask/legend checks. None provide compact-glyph advance widening, two-phase manual-first assembly-profile reservation with relocation/omission ledger, single-undo drag coalescing, or offscreen-owner label culling protection. -> **Candidate 4 (`manual-first-silkscreen-assembly-reserve`)**. |
| KiCad 10 board (`20260206`) & hierarchical schematic (`20260306`) import with UUID instance paths & bounded recursion (`#86`) | **Covered / Planned** | HyperRoute already targets KiCad `10.0.9` natively across board/project/DRU (`65`, `374`, `529`), hierarchical schematic reading/editing/cross-probing (`400`, `419`, `420`, `421`), and external schematic importers with isomorphism/loss reports (`659`). |
| Independent footprint mask/paste openings (`Opening`) and per-axis `paste_ratio_ppm` (`#86`) | **Covered / Planned** | Item `446` (`done`) already checks mask/paste openings and paste ratios; items `608`, `658`, `680` cover stencil transfer ratios, sculpted paste padstacks, and compensated stencil tooling. |
| Project `FORMAT_VERSION = 4` conditional version downgrade (`#86`) | **Out of scope** | HyperRoute performs lossless native edits on KiCad `.kicad_pcb`/`.kicad_sch` rather than maintaining a proprietary `.cwft` container. (Operational lesson: any versioned HyperRoute sidecar JSON should gate format bumps on all loss-sensitive optional fields.) |
| Windows AI CLI discovery, temp-file long prompts, per-request 64 MiB snapshot-at-attach staging & prompt-injection framing (`#81`, `#84`) | **Covered / Planned** | HyperRoute avoids external CLI PATH/arg-length issues via its supervised local `hyperroute-ai` worker over private inherited pipes (`620`, `done`) with loopback Browser Studio (`646`, `done`), offline datasheet PDF extraction (`653`, `open`), sandboxed local action plugins (`696`, `open`), and prompt-injection-isolated immutable-snapshot AI remediation (`699`, `open`). |
| Unsaved-work close/quit confirmations (`confirm.rs`, `quit.rs`), revert confirmation, schematic-owned delete protection, canvas-hint click guard, rule-reload tool-width sync (`#80`) | **Covered** | Covered by Phase BE & BK native shell/dialog/safe-recovery/editing items (`415`, `420`, `422`, `423`, `518`, `520`, `521`, `524`, all `done`) and constraint workbook (`654`). |
| Procedural 3D thermal-via-under-SMD-pad disambiguation (`is_thermal_via`, `#80`) | **Covered** | HyperRoute's parametric 3D generator (`src/package_3d.cpp`, item `402`) uses explicit `PackageFamily` and `is_thermal_pad` metadata rather than inferring pin-header bodies from pad drill holes. |
| Linux CJK `fc-match` fallback (`#69`) and `skrifa` CFF/TrueType Japanese optical vertical centering (`#85`) | **Out of scope** | HyperRoute's desktop UI is currently English-only with no i18n/CJK localization items in `1`–`700`. |
| Autorouting, negotiation, HDI/channels, placement, zone fill, ERC, Gerber/Excellon fab check | **Covered** | Unchanged in Copperweft since `v0.6.0`; prior Copperweft-inspired items `318`, `319`, `320` are all `done`. |
| Nix flake (`#71`, closed unmerged) | **Out of scope** | Unmerged upstream; HyperRoute ships signed platform archives and PCM packages via CI release gates. |

## Ranked genuinely new candidate items (deduplicated against `1`–`700`)

Full machine-readable specifications live in [proposed_plan_items.json](proposed_plan_items.json). All slugs, titles, scopes, tests, done criteria, and kill criteria are brand-free.

1. **`fdtd-late-power-drift-gate` (`P1`, depends on `539, 540, 543, 559`)** — *Monitor late-window DFT power drift and volumetric dielectric loss in FDTD radiation.* Adds self-consistent in-run volumetric dielectric-loss DFT accumulation and a zero-copy tail-boundary snapshot of `accepted`, `flux`, and `loss` powers in `FdtdHuygens` / `solve_fdtd_radiation` (`src/fdtd_radiation.cpp`), flagging frequency bins provisional when late power drift exceeds a configurable limit (default 2%) without duplicating 3D Yee field arrays.
2. **`dual-limit-drc-thermal-spoke-audit` (`P1`, depends on `108, 325, 329, 373, 414, 598`)** — *Attribute project-vs-fabrication DRC deltas and audit cached-fill thermal spokes.* Adds a KiCad-free pad-perimeter-crossing thermal-spoke counter for cached zone fills (`starved_thermal` against `min_resolved_spokes`, with explicit `unassessed` handling for zero-crossing pads) and a per-constraint dual-limit attribution ledger (`at_project_limit`, `at_fabrication_limit`, `fabrication_only`) respecting `.kicad_pro` rule severities and bare-NPTH gaps while never relaxing production fabrication gates.
3. **`schematic-overview-lod-declutter` (`P2`, depends on `419, 421, 450, 454`)** — *Add scale-adaptive large-schematic overview LOD and priority label decluttering.* Adds zoom-threshold LOD (`px/mm` + symbol-count threshold) in `GuiSchematicView` (`src/gui_schematic_view.cpp`) with deterministic priority-ordered screen-space label collision culling (`HighlightedNet > SelectedPart > SheetTitle > Reference > NetLabel`) and non-highlighted wire thinning, preserving hit testing and keeping static sheet exports full-detail by default with an opt-in `--detail overview` capture mode.
4. **`manual-first-silkscreen-assembly-reserve` (`P2`, depends on `197, 337, 450, 655`)** — *Reserve manual reference designator overrides first with compact glyph widening and assembly fallback.* Extends `src/designator_placement.cpp` and legend export with per-component manual pose/rotation/compact overrides (with widened glyph advance at compact heights), single-undo drag coalescing, offscreen-owner viewport-culling protection, and a deterministic two-phase assembly-mode legend reservation pass that places valid manual labels before automatic candidates and logs every relocation or omission.
