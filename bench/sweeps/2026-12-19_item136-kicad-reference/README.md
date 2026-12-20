# Item 136. KiCad 10.0.9 reference checks

The source base is HyperRoute `45cd6f567db40713e75d40b4d59ea4ed312948ec` on Windows.
Both `kicad-cli version` and `pcbnew.GetBuildVersion()` returned `10.0.9`.
The editor module wrote format `20260206` for an empty board.
Decision 42 keeps the version pins and baselines at 10.0.9.
The KiCad 11 comparison is open. Do not start item 162.

## Which paths use SWIG

This inventory applies to the source at the reference commit.
A search for direct imports alone misses the adapter and the interpreter probe.

| Path | Operation that needs the KiCad 10 Python module |
| --- | --- |
| `kicad_plugin/hyperroute/action.py` | Load the old action plugin inside the editor. |
| `kicad_plugin/hyperroute_ipc/hr_legacy.py` | Import `pcbnew` in `api()`. The standalone script probes the interpreter or exports a reference DSN for `tools/native_roundtrip_check.py --export-dsn`. |
| `hyperroute_ipc/hr_core.py`, `hr_bridge.py`, `route_preview.py` | The IPC plugin saves a copy. The bridge checks for `pcbnew` in another interpreter. Export and preview still need that interpreter. |
| `tools/kicad_roundtrip.py` | `_pcbnew()` uses the loaded module or calls the adapter. The legacy paths prepare a board, export a DSN, route in the editor, import an SES, read pads, count connections, measure copper, check class widths and finish the board. |
| `tools/gap_report.py`, `tools/incremental_check.py` | The legacy paths fill zones and inspect pads, move a footprint or read copper. |
| `tools/paired_bench.py`, `tools/rule_corpus.py` | The legacy paths read the module version or load boards to make rule variants and stand-ins. |
| `tools/other_routers.py` | The external pcb-routing bridge lists `pcbnew` as a dependency. |

The default harness can select SWIG if it finds the module.
Select the Python reader explicitly for a check without SWIG.
The `pcbnew` process in `tools/ipc_headless_check.py` is the editor executable.
Its name alone does not show a Python import.

## Reference matrix

The PC was in use. These are functional checks only.
The results below use the changes in this pull request.
The eight demos came from the KiCad 10.0.9 installation.
The other 21 boards came from the [KRT corpus](../../corpus/krt/README.md).
The test copied each board and its available project and rule files to a separate directory.
It kept all four `fb_t2q` cases.

- **Read** checks the original copy with the C++ reader.
- **Save/read** uses `pcbnew.LoadBoard` and `SaveBoard` on a copy. Then it checks the saved file with the same reader.
- **DSN** means that `kicad_roundtrip.prepare` wrote a board and a DSN from the original copy with SWIG disabled.
- **Bridge** checks the export command in `hr_bridge.py` with the KiCad 10.0.9 interpreter.
  It does not connect to the editor. The two DSN columns show copper layers / net pins.
- **Errors** and **open** are the counts of input DRC violations and unconnected items.
  These are separate counts. Neither is a change caused by routing.
- **Route** includes the router, SES import and DRC on the result.
- **IPC** means a live editor check. **11** covers every stage on the other version.
- **NR** means the check did not run. No comparison by DRC identity is available.

| Board | 10.0.9 read | 10.0.9 save/read | 10.0.9 DSN | 10.0.9 bridge | Errors | Open | 10.0.9 route | 10.0.9 IPC | 11 |
| --- | --- | --- | --- | --- | ---: | ---: | --- | --- | --- |
| `ecc83-pp` | pass | pass | 2 / 33 | 2 / 33 | 0 | 0 | NR | NR | NR |
| `interf_u` | pass | pass | 2 / 373 | 2 / 373 | 3 | 0 | NR | NR | NR |
| `pic_programmer` | pass | pass | 2 / 236 | 2 / 236 | 0 | 0 | NR | NR | NR |
| `StickHub` | pass | pass | 2 / 273 | 2 / 273 | 0 | 0 | NR | NR | NR |
| `multichannel_mixer-unrouted` | pass | pass | 2 / 280 | 2 / 280 | 0 | 148 | NR | NR | NR |
| `complex_hierarchy` | pass | pass | 2 / 165 | 2 / 165 | 1 | 0 | NR | NR | NR |
| `kit-dev-coldfire-xilinx_5213` | pass | pass | 4 / 812 | 4 / 812 | 0 | 0 | NR | NR | NR |
| `video` | pass | pass | 4 / 2046 | 4 / 2046 | 0 | 0 | NR | NR | NR |
| `cap_chain` | pass | pass | 2 / 8 | 2 / 8 | 0 | 4 | NR | NR | NR |
| `esp_prog` | pass | pass | 2 / 70 | 2 / 70 | 1 | 46 | NR | NR | NR |
| `fb_t2q_fresh` | pass | pass | 2 / 220 | 2 / 220 | 0 | 139 | NR | NR | NR |
| `fb_t2q_human` | pass | pass | 2 / 220 | 2 / 220 | 0 | 44 | NR | NR | NR |
| `fb_t2q_pairs` | pass | pass | 2 / 220 | 2 / 220 | 0 | 139 | NR | NR | NR |
| `fb_t2q_pairs2` | pass | pass | 2 / 220 | 2 / 220 | 0 | 139 | NR | NR | NR |
| `flat_hierarchy` | pass | pass | 2 / 238 | 2 / 238 | 5 | 87 | NR | NR | NR |
| `glasgow_revC` | pass | pass | 4 / 1130 | 4 / 1130 | 74 | 499 | NR | NR | NR |
| `haasoscope_pro_max_test` | pass | pass | 10 / 1070 | 10 / 1070 | 0 | 499 | NR | NR | NR |
| `lvds_converter_dualclk` | pass | pass | 2 / 76 | 2 / 76 | 0 | 54 | NR | NR | NR |
| `orangecrab_ext_pll` | pass | pass | 6 / 909 | 6 / 909 | 1213 | 499 | NR | NR | NR |
| `qfn_csi_underpad_diff` | pass | pass | 4 / 8 | 4 / 8 | 0 | 4 | NR | NR | NR |
| `qfn_diffpair_escape` | pass | pass | 2 / 6 | 2 / 6 | 3 | 2 | NR | NR | NR |
| `qfn_interior_pads` | pass | pass | 2 / 11 | 2 / 11 | 3 | 4 | NR | NR | NR |
| `qfn_underpad_coupling` | pass | pass | 2 / 8 | 2 / 8 | 1 | 0 | NR | NR | NR |
| `rp2350_fpga_eensy_prePlane` | pass | pass | 6 / 374 | 6 / 374 | 1053 | 116 | NR | NR | NR |
| `sonde_u` | pass | pass | 2 / 108 | 2 / 108 | 39 | 48 | NR | NR | NR |
| `splitflap_driver` | pass | pass | 2 / 284 | 2 / 284 | 5 | 201 | NR | NR | NR |
| `tigard` | pass | pass | 4 / 396 | 4 / 396 | 48 | 290 | NR | NR | NR |
| `ulx3s` | pass | pass | 4 / 1160 | 4 / 1160 | 283 | 499 | NR | NR | NR |
| `watchy` | pass | pass | 4 / 276 | 4 / 276 | 219 | 192 | NR | NR | NR |

## What the checks establish

The [board records](results.json) give SHA-256 values and the counts for each check.
The native check uses the C++ test helper `[.kicad_pcb_dump]`.
Set `KR_DUMP_PCB_IN` to a copy of the board and `KR_DUMP_PCB_OUT` to a new JSON file.
Run the helper once on the input and once on the copy that KiCad saved.
For each file, the writer must return the original bytes without edits.
It must also restore those bytes after the helper adds and removes one segment in memory.
All 58 reads passed both checks. The layer, pad, footprint, segment, arc, via and zone counts
agreed for each input and its saved copy. This tests the writer against its own input. KiCad can change the bytes when it saves a board.

The original reader accepted both test boards at `45cd6f56`.
The new tests require a diagnostic that names the record `future_copper` or the version `20260207`.
The reader checks top-level records. It does not validate every nested field.
Placement reads and writes preserve opaque board records for lossless edits.
Both paths reject a newer version. The separate Python reader has no equivalent version check.

### DSN checks

Use Python 3.13 and call `kicad_roundtrip.set_no_swig(True)` before `prepare`.
Check that the process did not import `pcbnew`.
For the second export, set `KR_NO_SWIG=0` and run `hr_bridge.py export BOARD DSN`
with the KiCad interpreter. This path keeps tracks and pours. The first path strips them.
Use `native_roundtrip_check.extract_dsn_summary` on both files.
Compare the copper layer and net pin counts. These checks do not prove geometry or net membership.
DSN hashes include the output path. Use the same path when comparing two runs of one exporter.

The first Python export for `multichannel_mixer-unrouted` had 11 copper layers.
The bridge had two. The demo has nine drawing layers with type `signal`.
The Python reader now checks the canonical layer name for the `.Cu` suffix.
It keeps the drawing layer aliases. The regression test failed before the change and passed after it.
Both exports now have two copper layers and 280 net pins.
The other 28 Python exports were byte-identical to the first run.
All 29 pairs now have equal layer counts and pin counts.

### DRC checks

Run `kicad-cli pcb drc --format json --severity-error --output REPORT BOARD`
on each original copy with its project files. Do not refill zones for this check.
For each report, sort the values of `kicad_roundtrip.violation_signature` for `violations`.
Keep duplicates. Hash the UTF-8 JSON array without spaces or a final newline.
This records the input errors. It excludes the separate list of unconnected items.
The hashes cannot identify which individual errors changed. Retain both reports for a comparison.
If a save changes UUIDs, check the affected items by position before attributing an error.

The earlier [demo record](../../history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json)
and [KRT record](../../history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json)
show zero new violations on all 29 boards at `80b3995`.
Those results do not test this change or establish a full SWIG-free run.
The [item 89 report](../2026-12-17_item89-harness/README.md) gives earlier SWIG-free checks on ECC83 and PIC.

### Native writer and copper layer alias checks (2026-12-20)

KiCad writes each copper layer's display name into the DSN and orders the stack as
`F.Cu`, `In1.Cu` through `InN.Cu`, and `B.Cu`.
A display name on one copper layer can equal the canonical name of another copper layer.
The native reader (`src/kicad_pcb.cpp`) now assigns `copper_order` and returns `copper_layer_names()`
in KiCad canonical stack order while keeping file order in `layers`.
The native writer (`KiCadPcb::canonical_copper_layer`, used by `src/cli.cpp` and `make_kicad_via`)
uses the DSN copper index to break name ties, and keeps canonical priority when native records pass `-1`.
`tools/kicad_noswig.py` now writes `(via blind ...)` for partial-span vias so KiCad 10.0.9 preserves
blind and buried via spans on reload.

Seven synthetic boards tested these rules on Ubuntu WSL with KiCad 10.0.9 (`kicad-cli 10.0.9` and
`pcbnew 10.0.9`): 4-layer KiCad 10 colliding aliases, 4-layer KiCad 10 reordered inner layers,
4-layer KiCad 8 legacy IDs (`0, 1, 2, 31`), 4-layer KiCad 8 reordered inner layers, 4-layer shadowed
canonical names, 2-layer swapped `F.Cu`/`B.Cu` display names, and 6-layer reordered inner layers.
On every board:
- `pcbnew.ExportSpecctraDSN` and `kicad_noswig.export_dsn_text` produced identical DSN layer names and indices.
- `hyperroute --pcb-in --pcb-out` and `kicad_noswig.import_ses_text` placed every routed track and blind,
  buried or through via on its expected canonical copper layer after `pcbnew.LoadBoard`.
- `kicad-cli pcb drc --severity-error` reported zero errors and zero open connections on every output board.

## Local tests

The Debug build used MinGW GCC 16.2.0 and two build jobs.
The focused run passed 26 C++ cases with 31,099 assertions.
Use the Catch filter `[kicad_pcb]~[via_spans]~[power_planes],[placement_io]`.
An earlier filter also selected four other tests.
Three of those tests called the router on synthetic boards outside the assigned slot.
They supply no evidence for the matrix. No benchmark ran.

Python 3.13 passed 128 selected tests. They covered the IPC adapter and bridge,
the corpus, the briefs, native file checks and SWIG-free parsing and export.

## Checks still open

- On KiCad 10.0.9, route each SWIG-free export, import the SES and check the result with DRC.
  Check the mixer before release. The change affects its routing input.
- Test the IPC plugin in a live editor. Check selection, save a copy, detect a board change,
  preview edits, apply them as one commit and discard a failed commit.
  The offline adapter tests use a simulated editor. The bridge test covers file export only.
- The SWIG table is a source inventory. The editor action, live route, scoring, rule variants,
  incremental checks and external router paths did not run as live workflows here.
- This check did not install or run KiCad 11. There are no candidate saves, native reads, exports,
  routes, imports, DRC reports, IPC calls or tool runs. A comparison by identity needs both versions.

### Proposed CI job

After Lee permits the comparison and packages are available, add a separate manual job.
Use an isolated runner and copies of the same 29 inputs. Record the package and file versions.
Check that the reader accepts each save or names the reason for refusal.
Run the harness without SWIG. Fail if a board or stage is missing.
Run the live IPC checks and probe each dependency in the table.
Archive the reports for both versions and compare the error identities with multiplicity.
Track harness failures under item 89 and IPC failures under item 92.
Keep the 10.0.9 gates and baselines unchanged.
