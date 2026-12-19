# Item 136. KiCad 10.0.9 reference checks

The reference is HyperRoute `45cd6f567db40713e75d40b4d59ea4ed312948ec` on Windows.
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
