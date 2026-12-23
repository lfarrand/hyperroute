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

Use Python 3.13 and call `kicad_roundtrip.prepare` with `reader=kicad_roundtrip.BoardReader(True)`.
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

## KiCad 10.99 nightly version refusal and downgrade referee checks (2026-12-20)

KiCad 10.99 nightly tools (`Sprocket`, `Backplane`, and `Cathode`) write board files with `(version 20261031)`.
Users convert these files to KiCad 10.0 (`20260206`) with `kicad-cli pcb downgrade`.

- `include/kr/kicad_pcb.hpp` defines `kMaxSupportedKiCadPcbVersion = 20260206` and `kKiCad1099NightlyBoardVersion = 20261031`.
- `src/kicad_pcb.cpp` and `tools/kicad_noswig.py` refuse `(version 20261031)` by name (`KiCad 10.99 nightly; maximum 20260206`) and instruct the user to run `kicad-cli pcb downgrade`.
- Both readers also refuse any future KiCad 11 board version above `20260206` with the same downgrade guidance, including when `UnknownBoardToken::Preserve` is active.
- `tests/test_kicad_pcb.cpp` (`[kicad_pcb][item136][input_referee]`) verifies that:
  - an un-downgraded `(version 20261031)` input is refused by both `read_kicad_pcb` and `verify_board_text_against_input_text`;
  - a clean downgraded `(version 20260206)` board passes Item 186 `verify_board_text_against_input_text` with 100% of pad centres, drills, nets, locked parts, and zones preserved (`0` violations);
  - synthetic downgrade defects fail with the exact Item 186 refusal codes (`referee.pad_pose_mismatch`, `referee.pad_drill`, `referee.net_partition_changed`, and `referee.locked_part_moved`).
- A live `kicad-cli 10.0.9 pcb upgrade` on a copy of `ecc83-pp.kicad_pcb` (`20241229` to `20260206`) passed `hyperroute --verify-against-input` (`passed: true`, 15 components, 33 copper pads).
- `hyperroute --input nightly_1099.kicad_pcb --preflight` exited with code `1` and named version `20261031` and `kicad-cli pcb downgrade`.

## Full 29-board SWIG-free (`KR_NO_SWIG=1`) audit on KiCad 10.0.9 (2026-12-20)

All 29 benchmark boards (8 KiCad 10.0.9 demos and 21 KRT boards) ran on Ubuntu 24.04 WSL (`kicad-cli 10.0.9`) with `KR_NO_SWIG=1` and `sys.modules["pcbnew"] = None` so no Python code could import `pcbnew`.
The PC was in use; these are functional checks only (no timing claims).

- **Native C++ reader (`read_kicad_pcb`)**: 29 of 29 boards parsed cleanly with 0 format or unknown-token refusals.
- **SWIG-free prepare, DSN export, SES import, and KiCad 10.0.9 DRC**: 29 of 29 boards completed `kicad_roundtrip.prepare`, `kicad_noswig.import_ses_text`, and `kicad-cli pcb drc --format json --severity-error` with `0` new DRC errors against the stripped board baseline (`orangecrab_ext_pll`: `205 == 205`, `rp2350_fpga_eensy_prePlane`: `104 == 104`).
- **Bounded live SWIG-free route + SES import + DRC + Item 186 referee** (`--threads 1 --max-iterations 2`, `sys.modules["pcbnew"] = None`):
  - `ecc83-pp`: `rc=0`, `20` routed, `0` open, `0` new DRC errors, `verify-against-input`: `passed`.
  - `cap_chain`: `rc=0`, `4` routed, `0` open, `0` new DRC errors, `verify-against-input`: `passed`.
  - `multichannel_mixer-unrouted`: `rc=0`, `160` on-board connections routed (`40` off-board excluded by decision 30), `0` new DRC errors, `verify-against-input`: `passed`.

| Board | Suite | Input version | Copper layers | DSN bytes | Orig DRC errors | Post-SES DRC errors | New DRC vs baseline |
| --- | --- | --- | ---: | ---: | ---: | ---: | --- |
| `ecc83-pp` | demo | `20241229` | 2 | 5470 | 0 | 0 | 0 new |
| `interf_u` | demo | `20241229` | 2 | 31657 | 3 | 0 | 0 new |
| `pic_programmer` | demo | `20260206` | 2 | 56982 | 0 | 0 | 0 new |
| `StickHub` | demo | `20250907` | 2 | 66259 | 0 | 0 | 0 new |
| `multichannel_mixer-unrouted` | demo | `20241030` | 2 | 42871 | 0 | 0 | 0 new |
| `complex_hierarchy` | demo | `20260206` | 2 | 64001 | 1 | 1 | 0 new |
| `kit-dev-coldfire-xilinx_5213` | demo | `20260206` | 4 | 118182 | 0 | 0 | 0 new |
| `video` | demo | `20260206` | 4 | 188041 | 0 | 0 | 0 new |
| `cap_chain` | krt | `20260206` | 2 | 3371 | 0 | 0 | 0 new |
| `esp_prog` | krt | `20260206` | 2 | 11596 | 1 | 1 | 0 new |
| `fb_t2q_fresh` | krt | `20260206` | 2 | 38727 | 0 | 0 | 0 new |
| `fb_t2q_human` | krt | `20211014` | 2 | 38727 | 0 | 0 | 0 new |
| `fb_t2q_pairs` | krt | `20260206` | 2 | 38727 | 0 | 0 | 0 new |
| `fb_t2q_pairs2` | krt | `20260206` | 2 | 38733 | 0 | 0 | 0 new |
| `flat_hierarchy` | krt | `20241229` | 2 | 36685 | 5 | 2 | 0 new |
| `glasgow_revC` | krt | `20260206` | 4 | 367440 | 74 | 74 | 0 new |
| `haasoscope_pro_max_test` | krt | `20241229` | 10 | 94596 | 0 | 0 | 0 new |
| `lvds_converter_dualclk` | krt | `20260206` | 2 | 11846 | 0 | 0 | 0 new |
| `orangecrab_ext_pll` | krt | `20260206` | 6 | 152297 | 1213 | 205 | 0 new vs stripped |
| `qfn_csi_underpad_diff` | krt | `20260206` | 4 | 6083 | 0 | 0 | 0 new |
| `qfn_diffpair_escape` | krt | `20260206` | 2 | 4738 | 3 | 0 | 0 new |
| `qfn_interior_pads` | krt | `20260206` | 2 | 5089 | 3 | 0 | 0 new |
| `qfn_underpad_coupling` | krt | `20260206` | 2 | 4854 | 1 | 0 | 0 new |
| `rp2350_fpga_eensy_prePlane` | krt | `20260206` | 6 | 69220 | 1012 | 104 | 0 new vs stripped |
| `sonde_u` | krt | `20241229` | 2 | 12779 | 39 | 35 | 0 new |
| `splitflap_driver` | krt | `20260206` | 2 | 45901 | 5 | 5 | 0 new |
| `tigard` | krt | `20260206` | 4 | 79601 | 48 | 48 | 0 new |
| `ulx3s` | krt | `20260206` | 4 | 140665 | 283 | 283 | 0 new |
| `watchy` | krt | `20260206` | 4 | 68585 | 219 | 219 | 0 new |

## Live SWIG-free audit of the five plan tools (`KR_NO_SWIG=1`)

Tested on `main` (`5b77f97a`) with `KR_NO_SWIG=1` and `sys.modules["pcbnew"] = None`:

| Tool | SWIG-free status (`KR_NO_SWIG=1`) | Live check result | Remaining legacy `pcbnew` path |
| --- | --- | --- | --- |
| `tools/compare_routes.py` | SWIG-free | `read_board` and `board_stats` passed on `ecc83-pp` with `pcbnew` blocked | None (uses `kicad_noswig`) |
| `tools/connectivity_score.py` | SWIG-free | `extract_kicad_board_snapshot` passed on `ecc83-pp` (33 pads, 13 nets, 59 items) | Delegates to `kicad_roundtrip` when `KR_NO_SWIG` is off |
| `tools/kicad_roundtrip.py` | SWIG-free when `KR_NO_SWIG=1` | `prepare`, `import_ses_text`, and DRC passed on all 29 boards with `pcbnew` blocked | Default fallback still probes `_pcbnew()` when `KR_NO_SWIG` is unset (item 89) |
| `tools/paired_bench.py` | SWIG-free when `KR_NO_SWIG=1` | `detect_kicad_build()` returned `10.0.9` with `pcbnew` blocked | Calls `kr._pcbnew().Version()` only when `KR_NO_SWIG` is unset |
| `tools/rule_corpus.py` | SWIG-free when `KR_NO_SWIG=1` | `make_variant` and `stand_in` (4 variants) passed on `ecc83-pp` with `pcbnew` blocked | Legacy `pcbnew.LoadBoard` branch runs only when `KR_NO_SWIG` is unset |

Other repository paths that still require `pcbnew` when SWIG is removed in KiCad 11:
- `kicad_plugin/hyperroute/action.py` (legacy KiCad 8/9/10 SWIG action plugin; discontinue on KiCad 11).
- `kicad_plugin/hyperroute_ipc/hr_bridge.py`, `hr_legacy.py`, `hr_core.py`, and `route_preview.py` (DSN export and refilled preview copies; track under item 92).
- `tools/gap_report.py` and `tools/incremental_check.py` legacy branches (track under item 89).
- `tools/other_routers.py` third-party `pcb-routing` external bridge dependency.

## IPC plugin KiCad 11 API surface audit (`kicad_plugin/hyperroute_ipc/`)

Audited against [REPORT-05](../../../docs/research/parallel-deep-research-2026-12-16/REPORT-05-kicad-platform-distribution.md):

| KiCad 11 change | Affected plugin code | Readiness status and follow-up |
| --- | --- | --- |
| SWIG `pcbnew` removal | `hr_core.export_dsn`, `hr_bridge.py` (`export`, `preview`), `route_preview.py` (`apply_changes_to_pcbnew_board`, `pcbnew.ZONE_FILLER`), `hr_legacy.py` | **Blocked on KiCad 11.** `hr_bridge.py` exits with code `3` (`NO_PCBNEW`) when `pcbnew` is absent. Replace export with `tools/kicad_noswig.py` or KiCad 11 IPC export, and replace preview zone refill with `kicad-cli pcb drc --refill-zones --save-board` or KiCad 11 IPC refill (item 92). |
| Headless `kicad-cli api-server` | `hr_kicad.connect`, `tools/ipc_headless_check.py` | **Ready to test on KiCad 11 RC.** `hr_kicad.connect` reads `KICAD_API_SOCKET` and `KICAD_API_TOKEN` via `kipy.KiCad`. Add a `kicad-cli api-server` launch mode to `tools/ipc_headless_check.py` so CI can test live IPC without a GUI window (item 92). |
| `kicad-python` bindings and raw protobufs | `hr_kicad.py` (`GetItems`, `FootprintInstance`, `ReferencePoint` workaround, `classes[net]._proto`, `begin_commit`/`push_commit`/`drop_commit`, `AddToSelection`), `requirements.txt` (`kicad-python>=0.7.0`) | **Needs live KiCad 11 RC verification.** Re-check private `._proto` access on line 183 and raw `FootprintInstance` unpacking against `kicad-python` 0.9.3+ and KiCad 11 protobuf schemas (item 92). |
| Net chains and IPC design rules | `hr_kicad.py` (`get_netclass_for_nets` fingerprint), `src/kicad_pcb.cpp` (`check_board_records`) | **Fails closed.** `src/kicad_pcb.cpp` refuses unknown top-level board records by name instead of misreading net-chain blocks. Extend board revision hashing and rule queries only after live KiCad 11 RC verification. |
| Microvia stacks (`microvia_aspect_ratio`, `microvia_stack_depth`) | `hr_kicad.py` (`_via_span`), `route_preview.py` (`VIATYPE_THROUGH` hardcoded at line 1637), `tools/kicad_noswig.py` (`via blind`) | **Needs KiCad 11 RC update.** `route_preview.py` currently creates only through vias during preview apply. Verify blind, buried, and stacked microvia protobuf fields and DRC rules on KiCad 11 RC (item 92). |

## Local tests (2026-12-20, WSL Ubuntu 24.04)

- Compilers (`-O3 -Werror`, 0 warnings):
  - `clang++-18 -std=c++20 -O3 -ffp-contract=off -Wall -Wshadow -Werror` on `src/kicad_pcb.cpp`, `src/placement_io.cpp`, `src/cli.cpp`, and `tests/test_kicad_pcb.cpp`.
  - `g++ -std=c++20 -O3 -ffp-contract=off -Wall -Wsequence-point -Werror` on `src/kicad_pcb.cpp`, `src/placement_io.cpp`, `src/cli.cpp`, and `tests/test_kicad_pcb.cpp`.
- Catch2 (`[kicad_pcb],[input_referee],[cli],[golden]`): 128 test cases passed (33,804 assertions); `[placement_io]`: 8 test cases passed (293 assertions).
- Coverage: `llvm-cov-18` changed-line C++ coverage `73/74` (`98.65%`); Python `trace` changed-line coverage on `tools/kicad_noswig.py` `20/21` (`95.2%`).
- Repository checks: `tools/check_options.py` (`153` options), `tools/check_version.py --sources` (`0.1.0`), `tools/check_findings.py` (`131` codes), and Python `unittest` suites passed.

## Checks still open

- **KiCad 11.0.0-rc1 installation and 4-stage comparison.** Neither Windows nor WSL has a KiCad 11.0.0-rc1 binary or container installed. Decision 42 keeps all baselines, pins, and default `kicad-cli` on KiCad `10.0.9`. Keep item 136 `in progress` and keep item 162 on hold until a separate KiCad 11 RC installation runs the 4-stage comparison and DRC identity diff.
- **Live KiCad GUI IPC editor loop.** Confirm live selection, preview, single-commit apply, and rollback in an interactive KiCad window (also tracked in item 7 and item 92).

## Proposed manual CI workflow template (KiCad 11 readiness)

Add this `workflow_dispatch`-only workflow when an official `kicad/kicad:11.0` container image is published and Lee authorises KiCad 11 comparison runs. It never triggers on pull requests or pushes and leaves all KiCad `10.0.9` gates and baselines unchanged.

```yaml
name: kicad11-readiness
# Manual-only KiCad 11 readiness comparison (Plan item 136, decision 42).
# Keeps all KiCad 10.0.9 baselines and required CI gates unchanged.
on:
  workflow_dispatch:
    inputs:
      kicad11_image:
        description: "Official KiCad 11 container image tag"
        required: true
        default: "kicad/kicad:11.0"
jobs:
  kicad11-matrix:
    runs-on: ubuntu-24.04
    timeout-minutes: 90
    container:
      image: ${ inputs.kicad11_image }
    env:
      KR_NO_SWIG: "1"
    steps:
      - uses: actions/checkout@v5
      - name: Record KiCad 11 version and check SWIG removal
        run: |
          kicad-cli version --format about
          python3 -c "import pcbnew" && echo "pcbnew=present" || echo "pcbnew=absent"
      - name: Build HyperRoute
        run: |
          cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF
          cmake --build build --parallel 4
      - name: Run 29-board SWIG-free native read, export, import, and DRC check
        run: |
          python3 tools/native_roundtrip_check.py --router build/hyperroute --no-swig --out kicad11-matrix
      - name: Probe headless kicad-cli api-server for IPC plugin
        run: |
          kicad-cli api-server --help
      - name: Archive KiCad 11 reports for DRC identity comparison
        if: always()
        uses: actions/upload-artifact@v7
        with:
          name: kicad11-readiness-matrix
          path: kicad11-matrix/
```
