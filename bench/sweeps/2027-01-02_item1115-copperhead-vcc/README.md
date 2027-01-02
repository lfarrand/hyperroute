# Item 1115. Trace the dangling VCC track in the Copperhead replay

On 2 January 2027, we replayed the archived Copperhead `completion` sessions on
separate clean copies of the public
[completion fixture](../../corpus/copperhead/test/fixtures/microboards/completion/),
routed the fixture with current defaults at `1` and `4` threads, traced the
origin of the `VCC` `B.Cu` dangling branch at `(117.8, 109.1) mm`, and confirmed
the exact commit that eliminated it from KiCad-exported sessions.

## Test conditions

- Host: Apple Silicon (`macOS-27.3.1-arm64`), Release build of HyperRoute from
  base commit `c571e08e924696e5a2e1d083142dc4973cad0f9e` (`origin/item-1061-drc-evidence`).
- KiCad: both `kicad-cli version` and KiCad bundled Python `pcbnew.GetBuildVersion()`
  reported `10.0.9`.
- DRC command (run with both errors and warnings enabled, never accepting a
  missing or truncated report as clean):
  `kicad-cli pcb drc --refill-zones --all-track-errors --severity-all --format json --output <report> <board.kicad_pcb>`
- Physical DRC comparison: `tools/drc_physical_compare.py` (`compare_reports()`).
- Project rules passed to `hyperroute`: `--edge-clearance-um 300.0`.
- This record makes no wall-clock speed claim.

## Input fixture and baseline

| Artifact | Path | SHA-256 | Notes |
|---|---|---|---|
| Public board | `bench/corpus/copperhead/test/fixtures/microboards/completion/board.kicad_pcb` | `88b1e578519a6b00567f4f61f3451c467209ea3fe09f2b04749132e5c0989292` | 2 copper layers, 6 nets, 14 open connections |
| Project rules | `bench/corpus/copperhead/test/fixtures/microboards/completion/board.kicad_pro` | `1d9f8343f668f6f9c6d22912051e81c4c306a358ea9533f5d347fb27abcc4d01` | `min_copper_edge_clearance = 0.3 mm` |
| Unrouted baseline DRC | [baseline.drc.json](baseline.drc.json) | `3035aa08496bdb927e74a98f272c4891c1e43c7d3f345a42ffcfb18311d62d66` | 14 unconnected items, 6 pre-existing `lib_footprint_issues` warnings |

## Controlled replay of archived sessions on both import paths

Both saved sessions were replayed onto clean copies of the unrouted completion
fixture through both import paths: KiCad `10.0.9` `pcbnew.ImportSpecctraSES`
(`BoardReader(no_swig=False)`) and the SWIG-free importer
`tools/kicad_noswig.py:import_ses` (`BoardReader(no_swig=True)`).

| Session | Session SHA-256 | Import path | Routed PCB SHA-256 | DRC report | Report SHA-256 | Unconnected | Old UUID verdict | Physical verdict | New physical findings |
|---|---|---|---|---|---|---:|---|---|---|
| Archived Item 105 (faulty) | `258a624d43c7b5962d979257f21c36bd3340b434e0136e140922d4b27ad11eb1` | `pcbnew` | `feb76a5333a73adf072c749cd5eb4089ac3d7e01e00c638b1d9ee90ad867c540` | [replay-item105_faulty-pcbnew.drc.json](replay-item105_faulty-pcbnew.drc.json) | `de544c130e5044dec1ac46e4c364be06b5a678bff84fe9183c54e475b1548502` | 0 | `clean` | `new` | 1 warning: `track_dangling` (`Track [VCC] on B.Cu, length 1.2728 mm` at `(117.8, 109.1)`) |
| Archived Item 105 (faulty) | `258a624d43c7b5962d979257f21c36bd3340b434e0136e140922d4b27ad11eb1` | `swig_free` | `85a55fa5f6cdbba5aa0b2f48f9e36f72b49faadd1734222d2afa6f5511c9d373` | [replay-item105_faulty-swig_free.drc.json](replay-item105_faulty-swig_free.drc.json) | `616112ce9b1c05dea4e46ca34ea8beaf7a59fb2cf8312310089bfb4b22958403` | 0 | `clean` | `new` | 1 warning: `track_dangling` (`Track [VCC] on B.Cu, length 1.2728 mm` at `(117.8, 109.1)`) |
| Archived Item 111 (clean control) | `7807791b28de74463b55e23de2d13d1d09a87c8c8be4c64635e13eac39c6c97b` | `pcbnew` | `6ade6e5badea7aa431c061a497644cb8e658066c245680b75c51e6a5d398e0c5` | [replay-item111_clean-pcbnew.drc.json](replay-item111_clean-pcbnew.drc.json) | `ac30c47796c6586efbef0298c8ef22cdc420a766137071e4a44fbb7fdd0890ad` | 0 | `clean` | `clean` | none |
| Archived Item 111 (clean control) | `7807791b28de74463b55e23de2d13d1d09a87c8c8be4c64635e13eac39c6c97b` | `swig_free` | `bdda50e55a82a9cf7a673fd1cea65ac38c6a73c7d637accf71f5893685aac00b` | [replay-item111_clean-swig_free.drc.json](replay-item111_clean-swig_free.drc.json) | `ca19afc6b7b2d2d266b895bed37f95b1b38aa8adcf4f9c412b3d38e0a7414d4a` | 0 | `clean` | `clean` | none |

Both import paths faithfully reproduce the `track_dangling` warning from the
archived Item 105 `.ses` file and agree on `clean` for the Item 111 control. The
fault is in the archived Item 105 `.ses` file itself, not in either importer.

## Crossing control (without via vs with connecting via)

Adding a single through via `(via Via[0-1]_600:300_um 1178000 -1091000)` at the
`(117.8, 109.1) mm` crossing to the archived Item 105 session
([control-item105-with-via.ses](control-item105-with-via.ses), SHA-256
`33cbb728121446074817840e6834a9cd7e67a738be302bee7da2e88dfa5744a3`) resolves the
`track_dangling` warning on both import paths:

- `pcbnew` import: [control-item105-with-via-pcbnew.drc.json](control-item105-with-via-pcbnew.drc.json) (`7f9272288ba2cb9fa5bd6276ad5f4878377860a9a64dbdcc2ab96424ffba253a`), `unconnected = 0`, `new_physical_verdict = "clean"`.
- `swig_free` import: [control-item105-with-via-swig_free.drc.json](control-item105-with-via-swig_free.drc.json) (`e9c97529f6e78b927fcc9b0ba525ca7af953d81d3f203d2da292c9bc06a9fd45`), `unconnected = 0`, `new_physical_verdict = "clean"`.

In native C++ checks (`tests/test_copperhead.cpp`), both the no-via and with-via
sessions report `0` `verify_routes()` clearance violations and `copper_connected() == true`
for all six nets (because all five `VCC` pads are already connected on `F.Cu`),
while `krtest::dangling_track_ends()` reports `(117800, -109100)` (`(117.8, 109.1) mm`)
without the via and is empty with the via.

## Current-default routing at 1 and 4 threads

Routing the original completion fixture with current defaults (`--edge-clearance-um 300.0`,
`--threads 1` and `--threads 4`) produces byte-identical `.ses` output across
thread counts on both DSN export paths, connects all `14/14` connections on `6`
nets with `0` verifier drops, `0` shorts, and `0` new warnings or errors on both
import paths:

| DSN export path | DSN SHA-256 | Saved `.ses` | `.ses` SHA-256 (`1t == 4t`) | Expansions | Connections | `pcbnew` import DRC | `swig_free` import DRC |
|---|---|---|---|---:|---:|---|---|
| `pcbnew` | `f4435657f74a7f7e245b29241652b849b691a83be1ac4c968556115b6eb10803` | [current-pcbnew.ses](current-pcbnew.ses) | `229bf8a375722f1bc0e9dc613d7841e0d6834dd8d6b05300be0067671c9b3b60` (`True`) | 463,467 | 14/14 | `clean` ([report](current-pcbnew-import-pcbnew.drc.json)) | `clean` ([report](current-pcbnew-import-swig_free.drc.json)) |
| `swig_free` | `f93739dc2556089fa86d4bf41eb9c46cd8bbcb9e236cb7091ab682e098649366` | [current-swig_free.ses](current-swig_free.ses) | `b534bda38e4a723d123cb4296ea385abcf409dc53b0e3eeb27f59f7ac63f142b` (`True`) | 468,208 | 14/14 | `clean` ([report](current-swig_free-import-pcbnew.drc.json)) | `clean` ([report](current-swig_free-import-swig_free.drc.json)) |

Diffing the archived Item 105 session against [current-pcbnew.ses](current-pcbnew.ses)
shows that every single wire and vertex on all six nets is byte-for-byte
identical except for the removal of the single dangling `B.Cu` `VCC` line:

```diff
       (net VCC
         (wire (path F.Cu 2500  1228000 -1083000  1202000 -1109000  1194000 -1109000))
         (wire (path F.Cu 2500  1156000 -1069000  1178000 -1091000  1178000 -1108000))
-        (wire (path B.Cu 2500  1178000 -1091000  1187000 -1082000  1312000 -1082000))
         (wire (path F.Cu 2500  1312000 -1098000  1308000 -1102000  1308000 -1120000  1308000 -1122000  1313000 -1127000  1314000 -1128000  1324000 -1128000  1332000 -1136000  1332000 -1153000  1332000 -1171000  1326000 -1177000  1314000 -1189000  1240000 -1189000  1235000 -1184000))
         (wire (path F.Cu 2500  1332000 -1153000  1331000 -1153000  1305000 -1153000  1236000 -1084000  1235000 -1084000))
       )
```

## Root cause trace

1. **Creation of the orphaned `B.Cu` branch in `src/router_cleanup.cpp` (`reroute_layer_changes_parallel` / `apply_stretch_nar`):**
   - After negotiation and initial cleanup on the `pcbnew` DSN, `VCC` had four
     connections and two vias: `c[1]` ran from `C1.1 (115.6, 106.9)` on `F.Cu`
     through a via at `(115.7, 107.0)` onto `B.Cu`, then back through a second
     via at `(117.8, 109.1)` onto `F.Cu` to `U1.8 (117.8, 110.8)`, while sibling
     `c[2]` tapped `c[1]` on `B.Cu` at `(117.8, 109.1)` and ran to through-hole
     pad `J1.1 (131.2, 108.2)` via `(118.7, 108.2)`.
   - First, `swap_0via` (`vias=2->1`) split `c[1]` at `k=23 = (B.Cu, 117.8, 109.1)`
     (shared with `c[2]`), replaced `c[1][0..23]` with a 0-via `F.Cu` wire
     `(117.8, 109.1) -> (115.6, 106.9)`, and appended suffix
     `c[4] = [(B.Cu, 117.8, 109.1), (F.Cu, 117.8, 109.1), ..., (F.Cu, 117.8, 110.8)]`
     carrying the remaining via at `(117.8, 109.1)`.
   - Next, `conn_0via` (`vias=1->0`) split `c[4]` at `k=1 = (F.Cu, 117.8, 109.1)`
     (shared with `c[1]`) and replaced the single-via stretch `c[4][0..1]` with
     an `F.Cu` bridge `(133.2, 115.2) -> (123.5, 108.4)` while appending suffix
     `c[5] = [(F.Cu, 117.8, 109.1) -> (F.Cu, 117.8, 110.8)]`.
   - Replacing `c[4][0..1]` deleted the via at `(117.8, 109.1)` while leaving
     sibling `c[2]` (`(B.Cu, 117.8, 109.1) -> (B.Cu, 118.7, 108.2) -> (B.Cu, 131.2, 108.2)`)
     in `states_[VCC].conns` anchored only at PTH pad `J1.1`, with its other end
     dangling on `B.Cu` directly underneath the `F.Cu` track junction at
     `(117.8, 109.1)`. The first segment from `(117.8, 109.1)` to `(118.7, 108.2)`
     has length `sqrt(0.9^2 + 0.9^2) = 1.2728 mm`.

2. **Why Item 105 (`3085c38d`, 17 Dec 2026) emitted and missed the warning:**
   - At `3085c38d`, `GridRouter::export_copper()` exported `states_[VCC].conns`
     directly without free-end trimming, writing `c[2]` into `board.ses`.
   - Item 105's KiCad DRC (`bench/sweeps/2026-12-17_item105-copperhead/completion/board.routed.drc.json`)
     included `"error"` severity only, omitting the `"warning"`-severity
     `track_dangling` finding.
   - `verify_routes()` checks clearances only, and `copper_connected()` checks
     pad-to-pad connectivity (already satisfied on `F.Cu`), so neither flagged
     the dead-end `B.Cu` stub.

3. **Why the Item 111 control (`345e8540`, 19 Dec 2026) did not produce it:**
   - Item 111 routed a DSN emitted by Copperhead's own `emitDsn` rather than
     KiCad's `pcbnew` DSN exporter, taking a different `VCC` topology that never
     created the `B.Cu` branch.

4. **Exact commit that eliminated the dangling track from KiCad-DSN exports:**
   - Commit `528408343fd1d89a06dcf62d01602a8bbf556a64`
     (*Item 231. Correct the four rejected large-board sessions (#419)*,
     23 Dec 2026) added `GridRouter::trim_free_ends()` in `src/router.cpp` and
     called it from `GridRouter::export_copper()`.
   - On current `HEAD`, `states_[VCC].conns` still contains the orphaned `B.Cu`
     connection `c[2]` (`before_conns = 6`) entering `export_copper()`, and
     `trim_free_ends()` cuts `c[2]` back from its unheld `(B.Cu, 117.8, 109.1)`
     end all the way to `J1.1` (`after_conns = 5`) before smoothing and `.ses`
     export.
   - Residual note for follow-up: because `trim_free_ends()` skips nets that own
     a copper plane (`b_.planes`), pruning orphaned sibling branches directly
     inside `router_cleanup.cpp` when `apply_stretch` / `apply_stretch_nar`
     removes a via stretch remains a worthwhile future hardening item (kept out
     of this evidence/regression change so default routing baselines stay
     unchanged).

## Machine-readable summary and regression tests

- Machine-readable evidence with every hash, rule, command, and DRC summary:
  [summary.json](summary.json).
- Python regression tests (offline evidence/refusal + live KiCad 10.0.9 + router):
  `tests/python/test_item1115_copperhead_vcc.py`.
- C++ regression tests (`verify_routes()`, `copper_connected()`, `dangling_track_ends()`,
  and 1t/4t route checks): `tests/test_copperhead.cpp`.
