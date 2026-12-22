# FYTA review inventory

[FYTA source at dc904df9](https://github.com/anarthrous-eda/FYTA/tree/dc904df95730e23e87b1bced56c91302d30a10e5). The static index covers 300 files. A row records automated processing, not execution. Test counts refer to lexical definitions. The guard column counts candidate lines for review, not observed skips. See the [report](FYTA.md) for the implementation paths and individual study results.

## Performance documents (6)

| File | Lines | Headings | Numeric table rows |
|---|---:|---:|---:|
| `docs/perf-build.md` | 1493 | 43 | 193 |
| `docs/perf-fem.md` | 1753 | 48 | 204 |
| `docs/perf-gpu.md` | 2511 | 71 | 256 |
| `docs/solve-experiments.md` | 1621 | 68 | 226 |
| `docs/solve-performance.md` | 156 | 6 | 3 |
| `docs/solve-profile.md` | 1559 | 51 | 70 |

## Study data (10)

| File | Lines | Finite numbers | Unavailable |
|---|---:|---:|---:|
| `studies/cfd_engine/results.json` | 1158 | 1076 | 4 |
| `studies/coupled2d/results.json` | 57 | 23 | 1 |
| `studies/eveloy_populated/results.json` | 411 | 337 | 0 |
| `studies/eveloy_semi/results.json` | 812 | 540 | 0 |
| `studies/eveloy_semi/results_before_fixes.json` | 344 | 228 | 0 |
| `studies/eveloy_semi/sweep.json` | 182 | 140 | 0 |
| `studies/lvel_tuning/results.json` | 339 | 209 | 0 |
| `studies/meinders_cube/results.json` | 255 | 183 | 0 |
| `studies/vented_chassis/results.json` | 102 | 80 | 0 |
| `studies/vented_chassis/results_fixed_properties.json` | 52 | 40 | 0 |

## Viewer (87)

| File | Lines | Tests | Guard lines |
|---|---:|---:|---:|
| `fyta/viewer/air_model_chip.py` | 271 | 0 | 0 |
| `fyta/viewer/air_region_view.py` | 313 | 0 | 0 |
| `fyta/viewer/app.py` | 47 | 0 | 0 |
| `fyta/viewer/assets.py` | 392 | 0 | 0 |
| `fyta/viewer/autosetup_dialog.py` | 300 | 0 | 0 |
| `fyta/viewer/bench_overlay.py` | 235 | 0 | 0 |
| `fyta/viewer/bench_style.py` | 210 | 0 | 0 |
| `fyta/viewer/bench_widgets.py` | 534 | 0 | 0 |
| `fyta/viewer/board_view.py` | 3811 | 0 | 0 |
| `fyta/viewer/chassis_import.py` | 307 | 0 | 0 |
| `fyta/viewer/chassis_tab.py` | 277 | 0 | 0 |
| `fyta/viewer/chassis_ui.py` | 344 | 0 | 0 |
| `fyta/viewer/checklist_tab.py` | 209 | 0 | 0 |
| `fyta/viewer/colour_schemes.py` | 61 | 0 | 0 |
| `fyta/viewer/colours.py` | 49 | 0 | 0 |
| `fyta/viewer/copper_clip.py` | 146 | 0 | 0 |
| `fyta/viewer/design_watch.py` | 225 | 0 | 0 |
| `fyta/viewer/edit_mark.py` | 54 | 0 | 0 |
| `fyta/viewer/features.py` | 527 | 0 | 0 |
| `fyta/viewer/features_panel.py` | 487 | 0 | 0 |
| `fyta/viewer/find_bar.py` | 281 | 0 | 0 |
| `fyta/viewer/fypa_copies/__init__.py` | 3 | 0 | 0 |
| `fyta/viewer/fypa_copies/editor_multiselect.py` | 175 | 0 | 0 |
| `fyta/viewer/fypa_copies/gl_mesh_viewer.py` | 7040 | 0 | 0 |
| `fyta/viewer/fypa_copies/navlib_camera.py` | 393 | 0 | 0 |
| `fyta/viewer/fypa_copies/numeric.py` | 164 | 0 | 0 |
| `fyta/viewer/fypa_copies/relief_axis.py` | 112 | 0 | 0 |
| `fyta/viewer/fypa_copies/scale_controls.py` | 815 | 0 | 0 |
| `fyta/viewer/fypa_copies/solve_progress.py` | 199 | 0 | 0 |
| `fyta/viewer/fypa_copies/spacemouse_nav.py` | 569 | 0 | 0 |
| `fyta/viewer/fypa_copies/string_list_editor.py` | 214 | 0 | 0 |
| `fyta/viewer/fypa_copies/tab_strip.py` | 572 | 0 | 0 |
| `fyta/viewer/fypa_copies/table_export.py` | 506 | 0 | 0 |
| `fyta/viewer/fypa_copies/table_filter.py` | 605 | 0 | 0 |
| `fyta/viewer/fypa_copies/theme.py` | 392 | 0 | 0 |
| `fyta/viewer/fypa_copies/toast.py` | 667 | 0 | 0 |
| `fyta/viewer/fypa_copies/tri_sampler.py` | 118 | 0 | 0 |
| `fyta/viewer/fypa_copies/via_kinds.py` | 87 | 0 | 0 |
| `fyta/viewer/fypa_copies/widgets.py` | 1404 | 0 | 0 |
| `fyta/viewer/gerber_import.py` | 1221 | 0 | 0 |
| `fyta/viewer/heatsink_dialog.py` | 714 | 0 | 0 |
| `fyta/viewer/heatsink_generator.py` | 1110 | 0 | 0 |
| `fyta/viewer/heatsink_library.py` | 658 | 0 | 0 |
| `fyta/viewer/heatsink_rated.py` | 353 | 0 | 0 |
| `fyta/viewer/help_tab.py` | 1167 | 0 | 0 |
| `fyta/viewer/help_tips.py` | 124 | 0 | 0 |
| `fyta/viewer/import_headings.py` | 195 | 0 | 0 |
| `fyta/viewer/kpi.py` | 101 | 0 | 0 |
| `fyta/viewer/launcher.py` | 393 | 0 | 0 |
| `fyta/viewer/layers_panel.py` | 370 | 0 | 0 |
| `fyta/viewer/lit_surface.py` | 462 | 0 | 0 |
| `fyta/viewer/live_theme.py` | 129 | 0 | 0 |
| `fyta/viewer/logo.py` | 209 | 0 | 0 |
| `fyta/viewer/mesh_locator.py` | 190 | 0 | 0 |
| `fyta/viewer/messages_tab.py` | 339 | 0 | 0 |
| `fyta/viewer/models_panel.py` | 322 | 0 | 0 |
| `fyta/viewer/offscreen_gl.py` | 232 | 0 | 0 |
| `fyta/viewer/package_dialog.py` | 154 | 0 | 0 |
| `fyta/viewer/page_list.py` | 137 | 0 | 0 |
| `fyta/viewer/part_editor.py` | 2054 | 0 | 0 |
| `fyta/viewer/part_import_dialog.py` | 949 | 0 | 0 |
| `fyta/viewer/prefs.py` | 746 | 0 | 0 |
| `fyta/viewer/realistic.py` | 366 | 0 | 0 |
| `fyta/viewer/recent_panel.py` | 438 | 0 | 0 |
| `fyta/viewer/region_editor.py` | 606 | 0 | 0 |
| `fyta/viewer/report_dialog.py` | 325 | 0 | 0 |
| `fyta/viewer/results_tab.py` | 395 | 0 | 0 |
| `fyta/viewer/run_button.py` | 61 | 0 | 0 |
| `fyta/viewer/sandbox_dialog.py` | 654 | 0 | 0 |
| `fyta/viewer/scale_bar.py` | 47 | 0 | 0 |
| `fyta/viewer/scenarios_tab.py` | 940 | 0 | 0 |
| `fyta/viewer/settings_file.py` | 327 | 0 | 0 |
| `fyta/viewer/settings_file_dialog.py` | 132 | 0 | 0 |
| `fyta/viewer/setup_chooser.py` | 390 | 0 | 0 |
| `fyta/viewer/setup_tabs.py` | 2356 | 0 | 0 |
| `fyta/viewer/snap_grid.py` | 239 | 0 | 0 |
| `fyta/viewer/sort_item.py` | 45 | 0 | 0 |
| `fyta/viewer/spread_widgets.py` | 168 | 0 | 0 |
| `fyta/viewer/stackup_view.py` | 623 | 0 | 0 |
| `fyta/viewer/surroundings_panel.py` | 365 | 0 | 0 |
| `fyta/viewer/title_bar.py` | 348 | 0 | 0 |
| `fyta/viewer/toggle_switch.py` | 87 | 0 | 0 |
| `fyta/viewer/unit_widgets.py` | 275 | 0 | 0 |
| `fyta/viewer/view_cube.py` | 476 | 0 | 0 |
| `fyta/viewer/view_toolbar.py` | 455 | 0 | 0 |
| `fyta/viewer/wheel_guard.py` | 76 | 0 | 0 |
| `fyta/viewer/window.py` | 3802 | 0 | 0 |

## Chassis (11)

| File | Lines | Tests | Guard lines |
|---|---:|---:|---:|
| `fyta/chassis/__init__.py` | 25 | 0 | 0 |
| `fyta/chassis/contacts.py` | 291 | 0 | 0 |
| `fyta/chassis/detect.py` | 281 | 0 | 0 |
| `fyta/chassis/enclosure.py` | 73 | 0 | 0 |
| `fyta/chassis/importer.py` | 96 | 0 | 0 |
| `fyta/chassis/model.py` | 387 | 0 | 0 |
| `fyta/chassis/run.py` | 114 | 0 | 0 |
| `fyta/chassis/setup.py` | 275 | 0 | 0 |
| `fyta/chassis/thermal.py` | 572 | 0 | 0 |
| `fyta/chassis/view.py` | 68 | 0 | 0 |
| `fyta/chassis/voxel.py` | 311 | 0 | 0 |

## Flow (20)

| File | Lines | Tests | Guard lines |
|---|---:|---:|---:|
| `fyta/cfd/__init__.py` | 26 | 0 | 0 |
| `fyta/cfd/_interpolation.py` | 50 | 0 | 0 |
| `fyta/cfd/check.py` | 251 | 0 | 0 |
| `fyta/cfd/coupling.py` | 1362 | 0 | 0 |
| `fyta/cfd/fv2d.py` | 610 | 0 | 0 |
| `fyta/cfd/fv3d.py` | 1003 | 0 | 0 |
| `fyta/cfd/geometry.py` | 166 | 0 | 0 |
| `fyta/cfd/gpu.py` | 1252 | 0 | 0 |
| `fyta/cfd/gpu_fv3d.py` | 970 | 0 | 0 |
| `fyta/cfd/gpu_loop.py` | 408 | 0 | 0 |
| `fyta/cfd/gpu_radiation.py` | 103 | 0 | 0 |
| `fyta/cfd/linsolve.py` | 715 | 0 | 0 |
| `fyta/cfd/mesh.py` | 483 | 0 | 0 |
| `fyta/cfd/nest.py` | 273 | 0 | 0 |
| `fyta/cfd/preview.py` | 95 | 0 | 0 |
| `fyta/cfd/quality.py` | 123 | 0 | 0 |
| `fyta/cfd/radiation.py` | 237 | 0 | 0 |
| `fyta/cfd/region.py` | 282 | 0 | 0 |
| `fyta/cfd/turbulence.py` | 271 | 0 | 0 |
| `fyta/cfd/warmup.py` | 143 | 0 | 0 |

## Importers (26)

| File | Lines | Tests | Guard lines |
|---|---:|---:|---:|
| `fyta/importers/__init__.py` | 12 | 0 | 0 |
| `fyta/importers/_cache_io.py` | 32 | 0 | 0 |
| `fyta/importers/allegro/__init__.py` | 35 | 0 | 0 |
| `fyta/importers/allegro/extract.py` | 503 | 0 | 0 |
| `fyta/importers/altium/__init__.py` | 4 | 0 | 0 |
| `fyta/importers/altium/extract.py` | 2916 | 0 | 0 |
| `fyta/importers/altium/variants.py` | 323 | 0 | 0 |
| `fyta/importers/bom.py` | 227 | 0 | 0 |
| `fyta/importers/design_source.py` | 133 | 0 | 0 |
| `fyta/importers/gerber/__init__.py` | 29 | 0 | 0 |
| `fyta/importers/gerber/attributes.py` | 661 | 0 | 0 |
| `fyta/importers/gerber/design.py` | 697 | 0 | 0 |
| `fyta/importers/gerber/extract.py` | 1940 | 0 | 0 |
| `fyta/importers/gerber/jobfile.py` | 155 | 0 | 0 |
| `fyta/importers/gerber/loader.py` | 34 | 0 | 0 |
| `fyta/importers/kicad/__init__.py` | 39 | 0 | 0 |
| `fyta/importers/kicad/extract.py` | 2022 | 0 | 0 |
| `fyta/importers/kicad/schematic_nets.py` | 432 | 0 | 0 |
| `fyta/importers/kicad/sexpr.py` | 212 | 0 | 0 |
| `fyta/importers/kicad/variants.py` | 104 | 0 | 0 |
| `fyta/importers/netclasses.py` | 199 | 0 | 0 |
| `fyta/importers/part_data.py` | 1304 | 0 | 0 |
| `fyta/importers/placement.py` | 476 | 0 | 0 |
| `fyta/importers/placement_parts.py` | 143 | 0 | 0 |
| `fyta/importers/sandbox.py` | 816 | 0 | 0 |
| `fyta/importers/tables.py` | 174 | 0 | 0 |

## Heatsinks (1)

| File | Lines | Tests | Guard lines |
|---|---:|---:|---:|
| `fyta/heatsinks.py` | 1269 | 0 | 0 |

## Tests and support (139)

| File | Lines | Tests | Guard lines |
|---|---:|---:|---:|
| `tests/__init__.py` | 0 | 0 | 0 |
| `tests/conftest.py` | 72 | 0 | 0 |
| `tests/data/chassis/generate.py` | 593 | 0 | 0 |
| `tests/data/chassis/stepwrite.py` | 257 | 0 | 0 |
| `tests/data/step/generate.py` | 320 | 0 | 0 |
| `tests/design_builder.py` | 142 | 0 | 0 |
| `tests/jedec_board.py` | 186 | 0 | 0 |
| `tests/test_air_model_visibility.py` | 96 | 3 | 0 |
| `tests/test_air_owner.py` | 32 | 1 | 0 |
| `tests/test_air_preview.py` | 134 | 6 | 0 |
| `tests/test_air_quality.py` | 482 | 19 | 0 |
| `tests/test_air_region_view.py` | 152 | 9 | 0 |
| `tests/test_air_transfer.py` | 95 | 2 | 0 |
| `tests/test_air_warmup.py` | 71 | 3 | 1 |
| `tests/test_allegro_import.py` | 189 | 7 | 3 |
| `tests/test_altium_custom_pads.py` | 75 | 4 | 0 |
| `tests/test_autosetup.py` | 243 | 9 | 0 |
| `tests/test_balance_guess.py` | 221 | 8 | 0 |
| `tests/test_barrels.py` | 463 | 18 | 0 |
| `tests/test_bench.py` | 504 | 15 | 1 |
| `tests/test_board_cache.py` | 188 | 6 | 1 |
| `tests/test_board_device.py` | 78 | 4 | 1 |
| `tests/test_board_release.py` | 83 | 3 | 1 |
| `tests/test_board_start.py` | 120 | 2 | 0 |
| `tests/test_board_upper.py` | 91 | 3 | 1 |
| `tests/test_bodies.py` | 609 | 23 | 0 |
| `tests/test_body_size_and_air.py` | 93 | 5 | 0 |
| `tests/test_cfd_air_physics.py` | 85 | 4 | 0 |
| `tests/test_cfd_coupling.py` | 261 | 11 | 0 |
| `tests/test_cfd_fv2d.py` | 48 | 3 | 0 |
| `tests/test_cfd_fv3d.py` | 80 | 3 | 0 |
| `tests/test_cfd_gpu_faces.py` | 197 | 5 | 1 |
| `tests/test_cfd_gpu_fallback.py` | 66 | 3 | 0 |
| `tests/test_cfd_gpu_loop.py` | 278 | 9 | 6 |
| `tests/test_cfd_gpu_lvel.py` | 48 | 1 | 1 |
| `tests/test_cfd_gpu_optional.py` | 56 | 2 | 0 |
| `tests/test_cfd_gpu_plan.py` | 759 | 20 | 2 |
| `tests/test_cfd_gpu_session.py` | 72 | 2 | 1 |
| `tests/test_cfd_linsolve.py` | 82 | 3 | 0 |
| `tests/test_cfd_mesh.py` | 176 | 11 | 0 |
| `tests/test_cfd_nest.py` | 156 | 6 | 0 |
| `tests/test_cfd_precision_gpu.py` | 191 | 8 | 1 |
| `tests/test_cfd_radiation.py` | 111 | 5 | 1 |
| `tests/test_cfd_region.py` | 113 | 11 | 0 |
| `tests/test_cfd_speed.py` | 321 | 16 | 1 |
| `tests/test_cfd_turbulence.py` | 82 | 5 | 0 |
| `tests/test_chassis.py` | 243 | 10 | 0 |
| `tests/test_chassis_fixtures.py` | 216 | 7 | 0 |
| `tests/test_clear_face.py` | 37 | 2 | 0 |
| `tests/test_cli.py` | 128 | 9 | 0 |
| `tests/test_clip_work.py` | 55 | 2 | 0 |
| `tests/test_convection.py` | 85 | 8 | 0 |
| `tests/test_cooling_extras.py` | 512 | 18 | 0 |
| `tests/test_copper_clip.py` | 31 | 1 | 0 |
| `tests/test_coupled_pattern.py` | 43 | 1 | 0 |
| `tests/test_coverage_wait.py` | 70 | 1 | 0 |
| `tests/test_deferred_numba.py` | 50 | 1 | 0 |
| `tests/test_deferred_report.py` | 72 | 2 | 0 |
| `tests/test_dense_boards.py` | 169 | 8 | 0 |
| `tests/test_features.py` | 48 | 4 | 0 |
| `tests/test_features_panel.py` | 226 | 5 | 0 |
| `tests/test_fem_closed_form.py` | 309 | 14 | 0 |
| `tests/test_fem_exchange.py` | 920 | 34 | 5 |
| `tests/test_fem_gaps.py` | 61 | 3 | 0 |
| `tests/test_fem_pattern.py` | 58 | 2 | 0 |
| `tests/test_fem_solved_air.py` | 39 | 2 | 0 |
| `tests/test_fem_values.py` | 45 | 2 | 0 |
| `tests/test_footprint_nodes.py` | 63 | 2 | 0 |
| `tests/test_fypa_crosscheck.py` | 73 | 1 | 0 |
| `tests/test_gerber.py` | 578 | 20 | 0 |
| `tests/test_gpu_board.py` | 542 | 19 | 1 |
| `tests/test_gpu_snapshots.py` | 104 | 3 | 1 |
| `tests/test_gui.py` | 3824 | 64 | 0 |
| `tests/test_gui_air_region.py` | 468 | 15 | 0 |
| `tests/test_gui_chassis.py` | 135 | 4 | 0 |
| `tests/test_gui_realistic.py` | 257 | 7 | 0 |
| `tests/test_gui_sandbox.py` | 317 | 14 | 0 |
| `tests/test_gui_versions.py` | 122 | 1 | 0 |
| `tests/test_heatsink_generator.py` | 233 | 6 | 0 |
| `tests/test_heatsinks.py` | 452 | 27 | 0 |
| `tests/test_help_tips.py` | 243 | 8 | 0 |
| `tests/test_jedec.py` | 38 | 3 | 0 |
| `tests/test_launcher_gpu.py` | 78 | 4 | 0 |
| `tests/test_legacy_names.py` | 28 | 3 | 0 |
| `tests/test_libraries.py` | 47 | 5 | 0 |
| `tests/test_mesh_crossings.py` | 80 | 4 | 0 |
| `tests/test_mesh_locator_bounds.py` | 34 | 1 | 0 |
| `tests/test_mesh_performance.py` | 147 | 8 | 0 |
| `tests/test_mesh_quality.py` | 134 | 7 | 0 |
| `tests/test_mesh_restore.py` | 110 | 4 | 0 |
| `tests/test_native_board.py` | 90 | 4 | 2 |
| `tests/test_native_cache.py` | 54 | 2 | 0 |
| `tests/test_native_fields.py` | 231 | 12 | 2 |
| `tests/test_native_product.py` | 129 | 4 | 2 |
| `tests/test_native_radiation.py` | 80 | 3 | 1 |
| `tests/test_native_window.py` | 40 | 1 | 1 |
| `tests/test_nest_interpolation.py` | 30 | 1 | 0 |
| `tests/test_parallel_regions.py` | 121 | 5 | 0 |
| `tests/test_part_import.py` | 529 | 33 | 0 |
| `tests/test_part_positions.py` | 72 | 3 | 0 |
| `tests/test_parts.py` | 129 | 10 | 0 |
| `tests/test_placement.py` | 267 | 17 | 0 |
| `tests/test_prepared_edges.py` | 41 | 2 | 0 |
| `tests/test_profile_comparison.py` | 322 | 16 | 0 |
| `tests/test_project_versions.py` | 211 | 10 | 0 |
| `tests/test_psi.py` | 69 | 4 | 0 |
| `tests/test_qfn_example.py` | 143 | 8 | 0 |
| `tests/test_realistic.py` | 233 | 15 | 0 |
| `tests/test_report_files.py` | 152 | 8 | 0 |
| `tests/test_sandbox_board.py` | 384 | 20 | 0 |
| `tests/test_save_blocks.py` | 224 | 12 | 0 |
| `tests/test_saved_prefetch.py` | 68 | 3 | 0 |
| `tests/test_scale_bar.py` | 53 | 4 | 0 |
| `tests/test_scenario_start.py` | 147 | 5 | 0 |
| `tests/test_scenario_stop.py` | 161 | 4 | 0 |
| `tests/test_scenarios.py` | 154 | 8 | 0 |
| `tests/test_settings_file.py` | 133 | 6 | 0 |
| `tests/test_sheet_width.py` | 19 | 1 | 0 |
| `tests/test_shell.py` | 54 | 3 | 0 |
| `tests/test_sink_contact.py` | 45 | 1 | 0 |
| `tests/test_small_regions.py` | 41 | 2 | 0 |
| `tests/test_snap_grid.py` | 61 | 5 | 0 |
| `tests/test_solve_cache.py` | 111 | 6 | 0 |
| `tests/test_solver_ahead.py` | 305 | 12 | 1 |
| `tests/test_solver_imports.py` | 41 | 2 | 0 |
| `tests/test_solver_reuse.py` | 345 | 14 | 1 |
| `tests/test_solver_speed.py` | 185 | 10 | 0 |
| `tests/test_sparse_regions.py` | 72 | 3 | 0 |
| `tests/test_spread.py` | 168 | 7 | 0 |
| `tests/test_stackup_tab.py` | 326 | 11 | 0 |
| `tests/test_step_model.py` | 293 | 20 | 0 |
| `tests/test_sun.py` | 283 | 14 | 0 |
| `tests/test_tab_strip_caption.py` | 27 | 1 | 1 |
| `tests/test_tri_order.py` | 67 | 3 | 0 |
| `tests/test_union_overlap.py` | 166 | 6 | 0 |
| `tests/test_units.py` | 195 | 10 | 0 |
| `tests/test_validation_examples.py` | 46 | 2 | 0 |
| `tests/test_wheel_guard.py` | 105 | 3 | 1 |
| `tests/test_worker_stop.py` | 78 | 1 | 0 |
