# Pull Request Follow-Up Audit (2026-12-31)

## Scope and pull request counts

This audit inspects pull requests `#400` to `#496` on `lfarrand/hyperroute` across open, closed, and merged states (`#492` does not exist).
It reads pull request descriptions, issue comments, review bodies, and review threads against `merge-train-30` (`2e1df13e7`) and the 1,042-item plan on `#491` (`831b2a107`).
An earlier audit ([2026-12-28 PR follow-up audit](../pr-followup-audit-2026-12-28/NOTES.md), merged in `#477`) already inspected all 473 pull requests from `#1` to `#476` and created Phase BT (`574` to `585`, all done).
This follow-up covers `#477` to `#496` and rechecks closed pull requests in `#400` to `#476` that closed as superseded on 2026-12-30.

| Status (`#400` to `#496`) | Count | Notes |
|---|---:|---|
| Merged | 41 | `#400` to `#488`, including Merge Trains 1 to 29 and `#477` |
| Closed | 49 | Superseded by merge trains or earlier PRs (including `#480`, `#486`, `#487`, and `#489`) |
| Open | 6 | `#490` (Merge Train 30, 34/35 green), `#491`, `#493` to `#496` (docs/guides stack) |
| Missing ID | 1 | `#492` does not exist |
| **Total existing PRs** | **96** | Verified against live source files on `2e1df13e7` and items `1` to `1042` |

## Follow-ups already tracked or fixed

The audit checked every deferred item in `#477` to `#496` against live source files and `docs/PLAN.md`:

- **PR `#486` review nit #2 (`tools/prompt_studio_ui.py`):** Already fixed on `2e1df13e7` (`job.warnings || []` on lines 761 and 764).
- **PR `#486` `conflict_preview` accessibility (`wx.STAY_ON_TOP`):** Already fixed on `main` in Merge Train 28/29.
- **PR `#488` `CL4-001` (`-DKR_AI_RUNTIME_AUTO_DETECT=ON` in release packages):** Already tracked in open Item `810`.
- **PR `#490` `polarfire-som` via-drill floor (`0.10 mm` vs `0.15 mm` `min_hole`, 199 `drill_out_of_range` errors):** Already tracked in `in progress` Item `232`.
- **PR `#490` `src/amd_rdna_squeeze_vulkan.cpp` `_Float16` portability and persistent ReBAR Vulkan pipeline reuse:** Already tracked in `in progress` Item `832`.
- **PR `#490` `--profile-corridors` overhead (`+6.0%` to `+22.3%`):** Already tracked in `in progress` Item `291`.
- **PR `#490` standalone Local AI UX live wiring (44 modules):** Already tracked in open Phase DS Items `1021` to `1028`.
- **PR `#489` (`t3/fullapp-qa-fixes-mt29`):** Verified zero unintegrated changes against `#490` (`5d2d00d74`, `e25f5ce1c`, `8c33b9d6b`) and closed as superseded.
- **PR `#496` oversized raw PNG (`docs/images/ai-guide/06-desktop-gui-workspace.png`, `5.30 MB`):** Losslessly compressed with zlib level 9 (`80 KB`, bit-identical RGBA pixels) in the docs merge train.

## Verified net-new follow-ups (Phase DU, items 1043 to 1046)

Live source inspection confirmed four uncaptured follow-ups not yet tracked in items `1` to `1042`:

| Item | Source PRs | Verified live defect or gap | Target files |
|---|---|---|---|
| **1043** | `#484`, `#486`, `#487` | `src/gui_runner.cpp:382` uses `fs::create_hard_link`, which fails on POSIX volumes without hard links (FAT32/exFAT); `kicad_plugin/hyperroute_ipc/prompt_studio.py:36-37` sets `KR_ROUTER=""` when `HYPERROUTE=""` is empty; `kicad_plugin/hyperroute_ipc/prompt_studio.py:183` checks `source.resolve() != source`, which rejects valid edits on macOS under `/var` -> `/private/var`; `tools/design_block.py:452` calls `os.rename(stage, output)` without bounded Windows `WinError 5` retry. | `src/gui_runner.cpp`, `kicad_plugin/hyperroute_ipc/prompt_studio.py`, `tools/design_block.py` |
| **1044** | `#487` | Built-in Schematic Editor symbols embed a HyperRoute library identity without shipping or registering a companion `sym-lib-table` library, producing a KiCad 10 ERC library-registration warning on stock installations. | `src/gui_schematic_editor.cpp`, `src/schematic_writer.cpp` |
| **1045** | `#486`, `#489` | Fast Placement preview cancellation discards the result only after the solver completes instead of stopping mid-solve, moving components on already-tracked boards leaves stale tracks that fail KiCad DRC with exit code 3, and desktop DSN preview draws polygon pads as bounding boxes instead of exact pad polygons. | `src/gui_fast_placement_panel.cpp`, `src/gui_quick_view.cpp`, `src/gui_quick_canvas.cpp` |
| **1046** | `#490` | `src/amd_bvh_hip.hip:6` includes Linux-only `<dlfcn.h>` unconditionally, blocking native Windows HIP compilation, and opt-in `KR_ENABLE_GPU_MIS_HIP` / `KR_GPU_ESCAPE_MACROS` builds lack cross-platform CMake wiring checks. | `src/amd_bvh_hip.hip`, `CMakeLists.txt` |
