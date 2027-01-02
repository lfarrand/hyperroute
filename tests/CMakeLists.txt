add_executable(kr_tests
  test_sexpr.cpp
  test_geometry.cpp
  test_exact_geometry.cpp
  test_exact_raster.cpp
  test_free_angle_window.cpp
  test_conflict_path_preview.cpp
  test_complete_draft_preview.cpp
  test_drc_refill_repair.cpp
  test_clearance_oracle.cpp
  test_dsn_reader.cpp
  test_board_input.cpp
  test_native_board_model.cpp
  test_cross_format.cpp
  test_native_copper_writer.cpp
  test_native_order.cpp
  test_allegro_reader.cpp
  test_eagle_reader.cpp
  test_altium_reader.cpp
  test_gerber_netlist_cert.cpp
  test_release_jobset.cpp
  test_export_redaction.cpp
  test_easyeda_reader.cpp
  test_easyeda_pro_reader.cpp
  test_gerber_reader.cpp
  test_field_mesh.cpp
  test_fdtd_cpu.cpp
  test_fdtd_accel.cpp
  test_fdtd_port.cpp
  test_fdtd_uncertainty.cpp
  test_fdtd_multiport_tdr.cpp
  test_fdtd_radiation.cpp
  test_fdtd_matching.cpp
  test_fdtd_checkpoint.cpp
  test_fdtd_multiport_tdr.cpp
  test_fdtd_discontinuity_extract.cpp
  test_kicad_pcb.cpp
  test_kicad11_compat.cpp
  test_circuit_json_io.cpp
  test_hr_format.cpp
  test_zone_polygon_editor.cpp
  test_kicad_pcb_stream.cpp
  test_zone_refill_preview.cpp
  test_design_block.cpp
  test_schematic_writer.cpp
  test_schematic_arrange.cpp
  test_schematic_editor.cpp
  test_sync_sch_pcb_workflow.cpp
  test_select_similar.cpp
  test_circuit_advisor_bridge.cpp
  test_ai_answer_verifier.cpp
  test_ai_schematic_copilot.cpp
  test_library_mech_audit.cpp
  test_idx_exchange.cpp
  test_plug_cable_transit.cpp
  test_harness_cut_list.cpp
  test_multiboard.cpp
  test_multi_layout_project.cpp
  test_schematic_lint.cpp
  test_copperhead.cpp
  test_layout_checks.cpp
  test_dru_rules.cpp
  test_dru_router.cpp
  test_hole_distances.cpp
  test_placement_io.cpp
  test_operating_power.cpp
  test_placement_reuse.cpp
  test_placement_rules.cpp
  test_test_access_audit.cpp
  test_dft_coverage.cpp
  test_boundary_scan_ict_proof.cpp
  test_bond_burial_gate.cpp
  test_test_point_inserter.cpp
  test_prog_recovery_access.cpp
  test_diff_pair_router.cpp
  test_diff_pair_concentric.cpp
  test_diff_pair_inspector.cpp
  test_antenna_feed_audit.cpp
  test_diff_channel_audit.cpp
  test_protection_audit.cpp
  test_ground_join_audit.cpp
  test_rigid_flex_audit.cpp
  test_rigid_flex_folds.cpp
  test_diff_pair_tuner.cpp
  test_current_sizing.cpp
  test_current_infer.cpp
  test_part_data.cpp
  test_thermal_airflow.cpp
  test_thermal_forced_air.cpp
  test_thermal_contacts.cpp
  test_interval_verify.cpp
  test_thermal_dc.cpp
  test_thermal_board_exchange.cpp
  test_thermal_validation.cpp
  test_thermal_verification.cpp
  test_thermal_sublayers.cpp
  test_via_current.cpp
  test_via_heating_calibration.cpp
  test_vmin_signoff.cpp
  test_pin_voltage_limits.cpp
  test_passive_ratings.cpp
  test_pdn_impedance.cpp
  test_mlcc_impedance.cpp
  test_mlcc_ripple_loss.cpp
  test_pdn_cavity.cpp
  test_mlcc_charge.cpp
  test_sense_tap.cpp
  test_shunt_spreading_audit.cpp
  test_bypass_reserve.cpp
  test_xsignal.cpp
  test_length_match.cpp
  test_strobe_offset_match.cpp
  test_trapezoid_serpentine.cpp
  test_movable_fills.cpp
  test_antipad_sliver_audit.cpp
  test_parallel_runs.cpp
  test_commutation_loop.cpp
  test_emc_audit.cpp
  test_panel.cpp
  test_converter_input_cap.cpp
  test_board_audit.cpp
  test_drc_defect_check.cpp
  test_semantic_silkscreen.cpp
  test_text_collision_audit.cpp
  test_fab_drawings.cpp
  test_output_job_controller.cpp
  test_footprint_gen.cpp
  test_package_3d.cpp
  test_adaptive_rdl_lithography.cpp
  test_fab_board_limits.cpp
  test_fab_price_tier.cpp
  test_workbench_palette_drawer.cpp
  test_fab_profile_audit.cpp
  test_fab_weight_mask_rules.cpp
  test_reference_transition.cpp
  test_finding_locations.cpp
  test_gate_loop.cpp
  test_audit_report.cpp
  test_rule_coverage.cpp
  test_rule_formula.cpp
  test_kicad_rule_support.cpp
  test_engine_activity.cpp
  test_copper_density.cpp
  test_net_bounds.cpp
  test_board_measure.cpp
  test_insulation.cpp
  test_fault_event_trace_audit.cpp
  test_isolation_slots.cpp
  test_copper_overlap.cpp
  test_insulation_construction.cpp
  test_router.cpp
  test_router_session_daemon.cpp
  test_manual_trace.cpp
  test_trace_drag.cpp
  test_trace_via_insert.cpp
  test_pair_part_drag.cpp
  test_ses_writer.cpp
  test_ses_import_compat.cpp
  test_cli.cpp
  test_job_spec.cpp
  test_worker_protocol.cpp
  test_ai_worker.cpp
  test_smooth.cpp
  test_route_quality.cpp
  test_route_tidy.cpp
  test_topology_lock.cpp
  test_auto_part_move.cpp
  test_clearance_metrics.cpp
  test_track_targets.cpp
  test_fuzz.cpp
  test_reverse_bar.cpp
  test_golden.cpp
  test_ray_query_router.cpp
  test_spatial_redundancy.cpp
  test_table_bounds.cpp
  test_estimate.cpp
  test_profile.cpp
  test_incremental.cpp
  test_preroute_pinout.cpp
  test_astar_heap.cpp
  test_radix_heap.cpp
  test_search_memo.cpp
  test_heuristic.cpp
  test_global_router.cpp
  test_scheduler.cpp
  test_speculate.cpp
  test_page_alloc.cpp
  test_class_tests.cpp
  test_off_board.cpp
  test_convergence.cpp
  test_via_reduce.cpp
  test_region_fixtures.cpp
  test_witnessed_repair.cpp
  test_clearance_memory.cpp
  test_pad_access_interval.cpp
  test_krt_boxed_in.cpp
  test_krt_no_terminal.cpp
  test_fine_pitch_access.cpp
  test_parallel_repair.cpp
  test_parallel_via_reduce.cpp
  test_endgame_budget.cpp
  test_paged_grid.cpp
  test_parallel_astar.cpp
  test_learned_potential.cpp
  test_search_contract.cpp
  test_search_efficiency.cpp
  test_portfolio.cpp
  test_portfolio_pareto.cpp
  test_via_price_hull.cpp
  test_variant_portfolio.cpp
  test_ai_route_proposals.cpp
  test_ai_portfolio_selector.cpp
  test_exact_clearance_simd.cpp
  test_power_planes.cpp
  test_rf_copper.cpp
  test_bga_power_reserve.cpp
  test_pour_island_bridge.cpp
  test_return_via_repair.cpp
  test_object_electrical_class.cpp
  test_layer_impedance_preview.cpp
  test_dc_drop_bottleneck.cpp
  test_power_stage_pours.cpp
  test_ccd_domains.cpp
  test_via_spans.cpp
  test_hdi_via_templates.cpp
  test_via_stubs.cpp
  test_backdrill.cpp
  test_via_span_congestion.cpp
  test_large_board_regions.cpp
  test_via_protection.cpp
  test_existing_normalize.cpp
  test_routing_plan.cpp
  test_optional_modes_182.cpp
  test_pin_constraints.cpp
  test_channel_arrays.cpp
  test_multichannel_rooms.cpp
  test_connector_edges.cpp
  test_gpu_placer.cpp
  test_legalize_runs.cpp
  test_placer.cpp
  test_ai_placement_proposer.cpp
  test_two_sided_groups.cpp
  test_mirrored_groups.cpp
  test_placement_crossing_cost.cpp
  test_rnd_tree.cpp
  test_teardrops.cpp
  test_live_view.cpp
  test_scene_2d.cpp
  test_bus_guidance.cpp
  test_bus_router.cpp
  test_swap_contract.cpp
  test_pin_permutation.cpp
  test_joint_pin_escape.cpp
  test_channel_swap.cpp
  test_swap_change_record.cpp
  test_wide_bus_swizzle.cpp
  test_hw_fw_fpga_cosynth.cpp
  test_adc_quiet_scheduler.cpp
  test_swap_schematic_apply.cpp
  test_conflict_sat.cpp
  test_core_grow.cpp
  test_diagnose_opens.cpp
  test_detour_via_explain.cpp
  test_unrouted_explain.cpp
  test_unrouted_explain_pool.cpp
  test_item385.cpp
  test_rnd_endgame.cpp
  test_via_renegotiate.cpp
  test_region_infer.cpp
  test_decoupling_placement.cpp
  test_datasheet_layout.cpp
  test_layout_copper.cpp
  test_designator_placement.cpp
  test_placement_intent.cpp
  test_floorplan_check.cpp
  test_floorplan_export.cpp
  test_block_floorplan.cpp
  test_approved_floorplan.cpp
  test_rule_areas.cpp
  test_rule_area_editor.cpp
  test_tool_access_audit.cpp
  test_regulator_feedback.cpp
  test_open_pin_audit.cpp
  test_signal_boundary_audit.cpp
  test_finding_order.cpp
  test_assembly_variant.cpp
  test_sensor_process_step_audit.cpp
  test_variant_cost.cpp
  test_assembly_stock.cpp
  test_pick_and_place_audit.cpp
  test_nozzle_pickup_audit.cpp
  test_supplier_placement.cpp
  test_passive_entry_audit.cpp
  test_axi_xray_dose_audit.cpp
  test_dfa_solder_audit.cpp
  test_assembler_gap_audit.cpp
  test_assembly_placement_audit.cpp
  test_msl_lot_xray_planner.cpp
  test_escape_lanes.cpp
  test_escape_site_density.cpp
  test_gpu_mis.cpp
  test_ai_device_select.cpp
  test_ai_npu.cpp
  test_gpu_capability.cpp
  test_gpu_bga_escape.cpp
  test_checkpoint.cpp
  test_native_checkpoint.cpp
  test_conflict_replay.cpp
  test_ai_route_trace.cpp
  test_ai_repair_ranker.cpp
  test_wave_replay.cpp
  test_thermal_placement.cpp
  test_place_route_loop.cpp
  test_ai_routability.cpp
  test_route_connection.cpp
  test_input_referee.cpp
  test_zone_signature.cpp
  test_zone_void_audit.cpp
  test_zone_fill_check.cpp
  test_zone_cutouts.cpp
  test_protected_areas.cpp
  test_board_workflow_checks.cpp
  test_widen_kept.cpp
  test_arc_chord_error.cpp
  test_free_angle_formats.cpp
  test_outline_shapes.cpp
  test_time_limit.cpp
  test_pex_extract.cpp
  test_receiver_noise_inspect.cpp
  test_schematic_sweeps.cpp
  test_em3d_cma.cpp
  test_em3d_contract.cpp
  test_em3d_layered_mesher.cpp
  test_em3d_regime.cpp
  test_em3d_pad_cutout.cpp
  test_em3d_verify.cpp
  test_em3d_macromodel.cpp
  test_switching_stress.cpp
  test_spice_sim.cpp
  test_spice_regime_bench.cpp
  test_external_spice_adapter.cpp
  test_transient_equivalence.cpp
  test_spice_gpu.cpp
  test_sparse_lu.cpp
  test_sparse_sweep_diag.cpp
  test_sparse_solver_dispatch.cpp
  test_sparse_lu_accelerate.cpp
  test_ibis.cpp
  test_canvas_focus_notes.cpp
  test_dense_hit_picker.cpp
  test_gui_document.cpp
  test_gui_activebom_collab.cpp
  test_gui_daily_ergonomics.cpp
  test_gui_history.cpp
  test_gui_inspector.cpp
  test_coedit_coordinator.cpp
  test_native_shell.cpp
  test_native_menus.cpp
  test_native_dialogs.cpp
  test_os_accessibility.cpp
  test_a11y_tree_nav.cpp
  test_hig_a11y_conformance.cpp
  test_save_review_markers.cpp
  test_copper_fault_overlay.cpp
  test_local_clearance.cpp
  test_net_stackup_preview.cpp
  test_multi_trace_gesture.cpp
  test_cross_probe.cpp
  test_schematic_guided_place.cpp
  test_pad_align_snap.cpp
  test_gui_layer_grid.cpp
  test_gui_model.cpp
  test_gui_schematic.cpp
  test_gui_schematic_editor.cpp
  test_gui_quick_view.cpp
  test_gui_runner.cpp
  test_scene_worker.cpp
  test_board_search.cpp
  test_studio_render.cpp
  test_scene_asset_cache.cpp
  test_project_resources.cpp
  test_step_mesh_solder.cpp
  test_gui_theme_custom.cpp
  test_gui_xray_view.cpp
  test_ai_datasheet_rag_bboxes.cpp
  test_ai_ghost_diff_and_hs_qual.cpp
  test_prototype_rework.cpp
  test_ai_slot0_speculative_arbiter.cpp
  test_ai_visual_lasso_vlm.cpp
  test_item217_vulkan_placer.cpp
  test_item263_process_profile_provenance.cpp
  test_item295_worker_shm.cpp
  test_item641_npu_ort_qual.cpp
  test_item95_large_board_scaling.cpp
  test_metal_scoped_kernels.cpp
  test_phase_cp_bench_diag.cpp
  test_phase_cp_hw_fw_bringup.cpp
  test_ai_bringup_fixture.cpp
  test_phase_cp_pareto_cost_cliff.cpp
  test_ai_cost_cliff_native.cpp
  test_ai_board_optimizer.cpp
  test_shop_preview.cpp
  test_semantic_merge_driver.cpp
  test_ci_card.cpp
  test_native_build_replay.cpp
  test_phase_cq_apple_metal_cpu.cpp
  test_phase_cq_zen5_longtail.cpp
  test_phase_cr_vlm_digitizer_router.cpp
  test_phase_cs_legalize_cuts.cpp
  test_phase_cs_replay_tui_srj.cpp
  test_phase_cs_routing_p1.cpp
  test_phase_cs_zone_refiller.cpp
  test_zone_refiller.cpp
  test_incremental_copper_healer.cpp
  test_phase_ct_p0.cpp
  test_phase_cv_cx_ext_spice_sandbox.cpp
  test_phase_cv_p1_hdi_wca_padstack.cpp
  test_hrpad_library.cpp
  test_phase_cw_p0_dfm_edrc_redact.cpp
  test_ipc4761_dfsc_audit.cpp
  test_phase_cw_p1_reuse_cam_hazard.cpp
  test_hazard_explorer_cockpit.cpp
  test_phase_cx_p1_ergo_dir_repair.cpp
  test_phase_cz_cx_fdtd_materials_keymaps.cpp
  test_keymap_presets.cpp
  test_phase_da_canvas_carousel_quickfill.cpp
  test_em3d_floquet_array.cpp
  test_phase_db_cma_floquet_thermal.cpp
  test_phase_db_optimetrics.cpp
  test_phase_dc_materials_eval_tsv.cpp
  test_physics_eval_harness.cpp
  test_phase_dc_mech_moisture_gasket.cpp
  test_phase_dd_fastpath_progressive_trust.cpp
  test_portable_from_chars.cpp
  test_ai_autopilot_and_house_memory.cpp
  test_ai_quiet_watch_incremental_codesign.cpp
  test_ai_tool_orchestrator.cpp
  test_amd_bvh_rayquery.cpp
  test_hip_library.cpp
  test_bvh_batch_filter.cpp
  test_gpu_vendor_scoped_kernels.cpp
  test_hip_exact_raster.cpp
  test_hip_explain_unrouted.cpp
  test_hip_wave_tables.cpp
  test_item211_part2_and_83_84_amd_gpu.cpp
  test_item212_amd_exact_raster.cpp
  test_item217_hip_placer.cpp
  test_item300_stickhub_and_board_mins.cpp
  test_phase_cf_backdrill_hyp.cpp
  test_phase_cf_dense_shove_replay.cpp
  test_phase_cf_si_screens_regional_stacks.cpp
  test_routed_si_checks.cpp
  test_phase_cn_emc_pdn_magnetics.cpp
  test_phase_cn_hs_rf_thermal.cpp
  test_specialty_power_rf.cpp
  test_phase_cn_power_protection.cpp
  test_phase_cn_sensing_leakage.cpp
  test_photoelectric_wlcsp_audit.cpp
  test_guard_tia_seebeck_audit.cpp
  test_phase_cp_dru_author.cpp
  test_gui_rule_lens.cpp
  test_phase_cp_subcircuit_synth.cpp
  test_phase_cq_amd_rdna.cpp
  test_phase_cq_cr_calibrate_voice.cpp
  test_phase_cs_land_pattern_crules.cpp
  test_phase_ct_p1_loop_3d.cpp
  test_phase_cu_rt_baker.cpp
  test_topological_cdt_router.cpp
  test_phase_cv_cw_scribble_sketch.cpp
  test_phase_cv_p0_copper_dfx.cpp
  test_phase_cv_p0_timing.cpp
  test_cset_workbook.cpp
  test_phase_cv_p1p2_si_console_dock.cpp
  test_si_pi_canvas_overlay.cpp
  test_phase_cw_final_rom_msri_reqif.cpp
  test_mbe_governance.cpp
  test_supply_chain_risk_msri.cpp
  test_phase_cw_p1_pdn_swizzle_multiboard.cpp
  test_multiboard_system_matcher.cpp
  test_multidomain_pdn_gen7.cpp
  test_phase_cx_git_kicad11.cpp
  test_project_files.cpp
  test_visual_time_machine.cpp
  test_phase_cx_p0_power_guard.cpp
  test_phase_da_stream_framing_lifecycle.cpp
  test_phase_db_eigenmode.cpp
  test_em3d_eigenmode.cpp
  test_phase_db_mesh_waveport_flex.cpp
  test_em3d_waveport.cpp
  test_em3d_bent_flex.cpp
  test_phase_dc_dataset_spec_play.cpp
  test_field_dataset_pipeline.cpp
  test_phase_dd_spatial_rules_brief.cpp
  test_item94_escape_recovery.cpp
  test_metal_explain_unrouted.cpp
  test_metal_wave_tables.cpp
  test_phase_cf_chains_delay_stackup.cpp
  test_native_chains.cpp
  test_phase_cr_intent_review_room.cpp
  test_phase_cs_placement_lb_closure.cpp
  test_phase_cs_layer_advisor.cpp
  test_phase_cu_pbr_post.cpp
  test_phase_cx_dfm_replay_tutorial.cpp
  test_gui_tutorial_engine.cpp
  test_phase_cy_cx_timemachine_viewonly.cpp
  test_em3d_field_calc.cpp
  test_em3d_sbr.cpp
  test_em3d_blackbox_comp.cpp
  test_phase_db_sbr_fieldcalc_comp.cpp
  test_phase_dc_thermal_mqs_vibro.cpp
  test_gui_ai_design_review_board.cpp
)
if(KR_HAS_CONCURRENT_LAN)
  target_sources(kr_tests PRIVATE test_phase_cv_cw_concurrent_lan.cpp test_lan_corouting.cpp test_lan_unified_codesign.cpp)
  target_link_libraries(kr_tests PRIVATE kr_concurrent_lan)
endif()
add_executable(kr_test_item202_metal_scoped_gpu test_item202_metal_scoped_gpu.cpp)
kr_link_core(kr_test_item202_metal_scoped_gpu)
target_include_directories(kr_test_item202_metal_scoped_gpu PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
if(MSVC)
  target_compile_options(kr_test_item202_metal_scoped_gpu PRIVATE /W4 /permissive- /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
else()
  target_compile_options(kr_test_item202_metal_scoped_gpu PRIVATE -Wall -Wextra $<$<BOOL:${KR_WERROR}>:-Werror>)
endif()
add_test(NAME item202_metal_scoped_gpu COMMAND kr_test_item202_metal_scoped_gpu)
foreach(_standalone_test IN ITEMS
    item202_intel_cuda_scoped_gpu
    items_213_216_amd_gpu
    item862_teardrops_parity
    items_213_216_metal_gpu
    phase_cs_style_session_backoff)
  add_executable(kr_test_${_standalone_test} test_${_standalone_test}.cpp)
  kr_link_core(kr_test_${_standalone_test})
  target_include_directories(kr_test_${_standalone_test} PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(kr_test_${_standalone_test} PRIVATE KR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  if(MSVC)
    target_compile_options(kr_test_${_standalone_test} PRIVATE /W4 /permissive- /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
  else()
    target_compile_options(kr_test_${_standalone_test} PRIVATE -Wall -Wextra $<$<BOOL:${KR_WERROR}>:-Werror>)
  endif()
  add_test(NAME ${_standalone_test} COMMAND kr_test_${_standalone_test} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endforeach()
if(APPLE)
  target_compile_definitions(kr_test_items_213_216_metal_gpu PRIVATE KR_METAL_TABLES=1)
endif()
add_executable(kr_mock_xyce mock_xyce.cpp)
add_executable(kr_spice_limit_probe test_phase_cv_cx_ext_spice_sandbox.cpp)
target_compile_definitions(kr_spice_limit_probe PRIVATE KR_SPICE_LIMIT_PROBE)
set_property(SOURCE test_phase_cv_cx_ext_spice_sandbox.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "KR_SPICE_PROBE_PATH=\"$<TARGET_FILE:kr_spice_limit_probe>\"")
# Sanitizers reserve more address space than the child can use.
if(NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  foreach(child kr_mock_xyce kr_spice_limit_probe)
    target_compile_options(${child} PRIVATE -fno-sanitize=all)
    target_link_options(${child} PRIVATE -fno-sanitize=all)
  endforeach()
endif()
set_target_properties(kr_mock_xyce PROPERTIES OUTPUT_NAME Xyce
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mock-xyce")
set_property(SOURCE test_external_spice_adapter.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "KR_MOCK_XYCE_DIR=\"$<TARGET_FILE_DIR:kr_mock_xyce>\"")
if(WIN32)
  # The capability-free AppContainer must be able to read the test binary.
  add_custom_command(TARGET kr_spice_limit_probe POST_BUILD
    COMMAND icacls "$<TARGET_FILE:kr_spice_limit_probe>" /grant "*S-1-15-2-1:RX" VERBATIM)
  add_custom_command(TARGET kr_mock_xyce POST_BUILD
    COMMAND icacls "$<TARGET_FILE:kr_mock_xyce>" /grant "*S-1-15-2-1:RX" VERBATIM)
endif()
add_dependencies(kr_tests kr_mock_xyce kr_spice_limit_probe)
add_executable(kr_scene_cli scene_cli_fixture.cpp)
add_executable(kr_scene_decoy scene_cli_fixture.cpp)
target_compile_definitions(kr_scene_decoy PRIVATE KR_SCENE_DECOY)
if(MINGW)
  target_link_options(kr_scene_cli PRIVATE -municode)
endif()
set_property(SOURCE test_ai_worker.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "KR_AI_WORKER=\"$<TARGET_FILE:hyperroute-ai>\"")
add_dependencies(kr_tests hyperroute-ai kr_ai_python)
target_link_libraries(kr_tests PRIVATE kr_ai)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(kr_ai_fixture ai_worker_fixture.cpp)
  target_link_libraries(kr_ai_fixture PRIVATE kr_ai)
  target_compile_options(kr_ai_fixture PRIVATE -Wall -Wextra -Wpedantic $<$<BOOL:${KR_WERROR}>:-Werror>)
  set_property(SOURCE test_ai_worker.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "KR_AI_FIXTURE=\"$<TARGET_FILE:kr_ai_fixture>\"")
  add_dependencies(kr_tests kr_ai_fixture)
endif()
set_property(SOURCE test_worker_protocol.cpp test_item295_worker_shm.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "KR_WORKER_CLI=\"$<TARGET_FILE:hyperroute>\"")
add_dependencies(kr_tests kr_scene_cli kr_scene_decoy kr_version_header hyperroute kr_backdrill kr_harness_cut_list kr_multiboard)
set_property(SOURCE test_gui_runner.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "KR_RUNNER_CLI=\"$<TARGET_FILE:hyperroute>\"")
set_property(SOURCE test_live_view.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "KR_SCENE_CLI=\"$<TARGET_FILE:kr_scene_cli>\""
  "KR_SCENE_DECOY=\"$<TARGET_FILE:kr_scene_decoy>\"")
# Link the dependent archive first so the linker needs kr_core only once.
target_link_libraries(kr_tests PRIVATE kr_spice_regimes)
kr_link_core(kr_tests Catch2::Catch2WithMain ${CMAKE_DL_LIBS})
if(SQLite3_FOUND AND KR_SQLITE_DESERIALIZE)
  target_compile_definitions(kr_tests PRIVATE KR_MSRI_SQLITE=1)
  target_link_libraries(kr_tests PRIVATE SQLite::SQLite3)
endif()
if(KR_BUILD_GUI)
  target_sources(kr_tests PRIVATE ../src/gui_xray_canvas.cpp ../src/gui_dialogs.cpp
    ../src/gui_activebom_collab_panel.cpp ../src/gui_history_panel.cpp ../src/gui_project_files_panel.cpp ../src/gui_visual_time_machine.cpp)
  set_property(SOURCE test_project_files.cpp test_visual_time_machine.cpp APPEND PROPERTY COMPILE_DEFINITIONS KR_TEST_PROJECT_PANEL)
  set_property(SOURCE test_gui_activebom_collab.cpp APPEND PROPERTY COMPILE_DEFINITIONS KR_TEST_BOM_PANEL)
  set_property(SOURCE test_gui_history.cpp APPEND PROPERTY COMPILE_DEFINITIONS KR_TEST_HISTORY_PANEL)
  target_link_libraries(kr_tests PRIVATE kr_imgui)
  target_compile_definitions(kr_tests PRIVATE KR_TEST_XRAY_CANVAS)
  if(WIN32)
    target_link_libraries(kr_tests PRIVATE comdlg32 ole32 shell32)
  endif()
endif()
if(MSVC)
  set_property(SOURCE test_project_files.cpp test_gui_schematic_editor.cpp test_gui_workspace.cpp test_fault_event_trace_audit.cpp
    APPEND PROPERTY COMPILE_OPTIONS /W4 $<$<BOOL:${KR_WERROR}>:/WX>)
  set_source_files_properties(test_hr_format.cpp test_ai_device_select.cpp PROPERTIES COMPILE_OPTIONS "/W4")
  target_link_libraries(kr_tests PRIVATE dxgi)
  target_compile_options(kr_tests PRIVATE /bigobj)
  set_property(SOURCE test_em3d_sbr.cpp APPEND PROPERTY COMPILE_OPTIONS /W4)
  set_property(SOURCE test_rf_copper.cpp APPEND PROPERTY COMPILE_OPTIONS /W4)
  set_property(SOURCE test_adaptive_rdl_lithography.cpp APPEND PROPERTY COMPILE_OPTIONS /W4)
  set_source_files_properties(test_idx_exchange.cpp PROPERTIES COMPILE_OPTIONS /W4)
  set_source_files_properties(test_ai_repair_ranker.cpp PROPERTIES COMPILE_OPTIONS /W4)
  set_source_files_properties(test_ray_query_router.cpp PROPERTIES COMPILE_OPTIONS /W4)
  if(KR_WERROR)
    target_compile_options(kr_tests PRIVATE /WX)
  endif()
else()
  target_compile_options(kr_tests PRIVATE -Wall -Wextra)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(kr_tests PRIVATE -Wshorten-64-to-32)
  endif()
  if(KR_WERROR)
    target_compile_options(kr_tests PRIVATE -Werror)
  endif()
endif()
target_include_directories(kr_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
# Forward slashes: a Windows CMAKE_SOURCE_DIR in a C string would treat \t and \b as escapes.
file(TO_CMAKE_PATH "${CMAKE_SOURCE_DIR}" KR_SOURCE_DIR_CMAKE)
target_compile_definitions(kr_tests PRIVATE "KR_SOURCE_DIR=\"${KR_SOURCE_DIR_CMAKE}\"")
target_compile_definitions(kr_tests PRIVATE KR_REJECTED_SEED_DSN="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/rejected-seed.dsn")
if(KR_PERSISTENT_RT)
  file(TO_CMAKE_PATH "${CMAKE_BINARY_DIR}/persistent.spv" KR_PERSISTENT_RT_SHADER_CMAKE)
  set_property(SOURCE test_ray_query_router.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "KR_PERSISTENT_RT_SHADER=\"${KR_PERSISTENT_RT_SHADER_CMAKE}\"")
  target_include_directories(kr_tests PRIVATE "${CMAKE_SOURCE_DIR}/bench/gridless_rt")
endif()
include(Catch)
catch_discover_tests(kr_tests)
add_test(NAME spice_regime_ci COMMAND spice_regime_bench --ticer --diagnostics)

if(KR_SPICE_ACCELERATE AND CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND KR_ACCELERATE_FRAMEWORK)
  target_compile_definitions(kr_tests PRIVATE KR_TEST_SPICE_ACCELERATE=1)
  # vecLib reads its thread limit at process startup. Never set it in the solver.
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/accelerate_repeat.cmake" CONTENT [=[
    execute_process(COMMAND sw_vers -productVersion OUTPUT_VARIABLE os OUTPUT_STRIP_TRAILING_WHITESPACE)
    foreach(mode IN ITEMS single single default default)
      if(mode STREQUAL "single")
        set(setting VECLIB_MAXIMUM_THREADS=1)
      else()
        set(setting --unset=VECLIB_MAXIMUM_THREADS)
      endif()
      execute_process(COMMAND "${CMAKE_COMMAND}" -E env "${setting}" KR_ACCELERATE_REPORT=1 "${exe}" "[lu_parity],[item636]"
                      OUTPUT_VARIABLE log RESULT_VARIABLE status)
      if(NOT status STREQUAL "0")
        message(FATAL_ERROR "${log}")
      endif()
      # The native storage estimates and clocks are local to the process.
      string(REGEX MATCHALL "SPARSE_JOB [^\n]*,\"local\":" decisions "${log}")
      if(NOT decisions OR (DEFINED expected AND NOT decisions STREQUAL expected))
        message(FATAL_ERROR "Sparse job records are missing or differ between processes")
      endif()
      set(expected "${decisions}")
      string(REGEX MATCHALL "LU trial[ 0-9]+" bits "${log}")
      if(NOT bits)
        message(STATUS "Accelerate sparse LU unavailable")
        return()
      endif()
      string(REGEX MATCHALL "LU stats[^\n]+" metrics "${log}")
      message(STATUS "macOS ${os} ${setting} ${metrics}")
      if(mode STREQUAL "single")
        if(DEFINED reference AND NOT bits STREQUAL reference)
          message(FATAL_ERROR "Single-thread Accelerate result bytes differ")
        endif()
        set(reference "${bits}")
      else()
        if(DEFINED previous AND NOT bits STREQUAL previous)
          message(STATUS "Accelerate result bytes differ between default runs")
        endif()
        if(NOT bits STREQUAL reference)
          message(STATUS "Default Accelerate result bytes differ from the single-thread result")
        endif()
        set(previous "${bits}")
      endif()
    endforeach()
  ]=] @ONLY)
  add_test(NAME accelerate_repeat COMMAND ${CMAKE_COMMAND} "-Dexe=$<TARGET_FILE:kr_tests>"
           -P "${CMAKE_CURRENT_BINARY_DIR}/accelerate_repeat.cmake")
  set_tests_properties(accelerate_repeat PROPERTIES SKIP_REGULAR_EXPRESSION "Accelerate sparse LU unavailable")
endif()

if(KR_BUILD_GUI)
  add_executable(kr_gui_tests test_gui_workspace.cpp test_cross_probe_view.cpp test_gui_runner.cpp
    test_gui_net_stackup_preview.cpp
    ../src/gui_icon.cpp
    ../src/gui_schematic_view.cpp
    ../src/gui_quick_canvas.cpp
    ../src/gui_layer_grid_canvas.cpp
    ../src/gui_xray_canvas.cpp
    test_gui_board_search.cpp ../src/gui_board_search.cpp
    ../src/gui_hazard_explorer_panel.cpp test_gui_hazard_explorer_panel.cpp
    ../src/gui_app.cpp ../src/gui_matrix_panel.cpp ../src/gui_history_panel.cpp ../src/gui_dialogs.cpp ../src/gui_project_files_panel.cpp ../src/gui_visual_time_machine.cpp)
  target_include_directories(kr_gui_tests PRIVATE ../src)
  target_compile_definitions(kr_gui_tests PRIVATE KR_TEST_RUNNER_BUTTONS "KR_SOURCE_DIR=\"${KR_SOURCE_DIR_CMAKE}\"")
  if(KR_HAS_CONCURRENT_LAN)
    target_link_libraries(kr_gui_tests PRIVATE kr_concurrent_lan)
    target_compile_definitions(kr_gui_tests PRIVATE KR_HAS_CONCURRENT_LAN=1)
  endif()
  kr_link_core(kr_gui_tests kr_imgui Catch2::Catch2WithMain)
  if(WIN32)
    target_link_libraries(kr_gui_tests PRIVATE comdlg32 ole32 shell32)
  endif()
  add_dependencies(kr_gui_tests kr_version_header hyperroute)
  catch_discover_tests(kr_gui_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endif()

find_program(KR_NODE_EXECUTABLE node)
if(KR_BUILD_GUI AND Python3_Interpreter_FOUND AND KR_NODE_EXECUTABLE AND NOT CMAKE_CONFIGURATION_TYPES)
  add_test(NAME full_app_qa COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/full_app_qa.py"
           "${CMAKE_BINARY_DIR}")
  set_tests_properties(full_app_qa PROPERTIES RUN_SERIAL TRUE)
endif()
if(KR_NODE_EXECUTABLE)
  add_test(NAME live_replay_controls COMMAND "${KR_NODE_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/live_replay.mjs")
  add_test(NAME scene_2d_browser COMMAND "${KR_NODE_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/scene_2d.mjs" $<TARGET_FILE:kr_tests>)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME hrproof_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/python/hrproof_cli.py" "$<TARGET_FILE:kr_tests>" "$<TARGET_FILE:hrproof-verify>")
  set_property(SOURCE test_circuit_advisor_bridge.cpp test_ai_answer_verifier.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "KR_ADVISOR_PYTHON=\"${Python3_EXECUTABLE}\"")
  set_property(SOURCE test_gui_runner.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "KR_RUNNER_PYTHON=\"${Python3_EXECUTABLE}\"")
  add_test(NAME python_router_session COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/python/test_router_session.py)
  set_tests_properties(python_router_session PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>" TIMEOUT 60)
  add_test(NAME python_package_ai_runtime COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/python/test_package_ai_runtime.py)
  set_tests_properties(python_package_ai_runtime PROPERTIES TIMEOUT 180 ENVIRONMENT
    "KR_NATIVE_WORKER=$<TARGET_FILE:hyperroute-ai-worker>;KR_AI_MANIFEST=${CMAKE_BINARY_DIR}/ai_runtime_manifest.json")
  if(WIN32)
    set_property(TEST python_package_ai_runtime APPEND PROPERTY ENVIRONMENT
      "KR_AI_PROBE=$<TARGET_FILE:kr_ai_package_probe>")
  endif()
  add_test(NAME python_ai_worker COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_worker.py)
  set_tests_properties(python_ai_worker PROPERTIES TIMEOUT 90 ENVIRONMENT
    "KR_AI_WORKER=$<TARGET_FILE:hyperroute-ai>;KR_AI_BINDING=$<TARGET_FILE:kr_ai_python>")
  add_test(NAME python_worker_client COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/python/test_worker_client.py)
  set_tests_properties(python_worker_client PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>" TIMEOUT 120)
  add_executable(kr_verify_fixture verify_fixture.cpp)
  kr_link_core(kr_verify_fixture)
  target_include_directories(kr_verify_fixture PRIVATE ${CMAKE_SOURCE_DIR}/src)
  add_test(NAME python_live_scene COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_live_scene.py)
  set_tests_properties(python_live_scene PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>" TIMEOUT 25)
  add_test(NAME python_route_identity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_route_identity.py)
  add_test(NAME python_tools COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tools.py)
  add_test(NAME python_fit_estimate COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_fit_estimate.py)
  add_test(NAME python_complex_dru_dsn COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_complex_dru_dsn.py)
  add_test(NAME python_kicad11_differences COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_kicad11_differences.py)
  add_test(NAME python_srj COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_srj.py)
  set_tests_properties(python_srj PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  if(KR_BUILD_PYTHON)
    set_property(TEST python_srj APPEND PROPERTY ENVIRONMENT "KR_PYTHON_DIR=$<TARGET_FILE_DIR:kr_python>")
  endif()
  add_test(NAME python_external_bench COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_external_bench.py)
  set_tests_properties(python_tools PROPERTIES ENVIRONMENT
    "KR_VERIFY_FIXTURE=$<TARGET_FILE:kr_verify_fixture>;KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 205: choose between a control and a bypass trial after a refill (KiCad is replaced by a stub).
  add_test(NAME python_drc_refill_repair COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_drc_refill_repair.py)
  add_test(NAME python_bypass_refill COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_bypass_refill.py)
  add_test(NAME python_paired_bench COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_paired_bench.py)
  add_test(NAME python_variant_matrix COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_variant_matrix.py)
  add_test(NAME python_variant_fab_export COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_variant_fab_export.py)
  add_test(NAME python_gap_report COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gap_report.py)
  set_tests_properties(python_gap_report PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  add_test(NAME python_blind_review COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_blind_review.py)
  add_test(NAME python_demo_access COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_demo_access.py)
  add_test(NAME python_tiled_video COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tiled_video.py)
  add_test(NAME python_gpu_bga_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gpu_bga_check.py)
  # Every option documented (usage text, README.md), and the version written only in CMakeLists.txt.
  add_test(NAME python_native_gpu_bench COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_native_gpu_bench.py)
  add_test(NAME python_checks COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_checks.py)
  set_tests_properties(python_checks PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_build_gui_guide_pdf COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_build_gui_guide_pdf.py)
  add_test(NAME python_build_cli_guide_pdf COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_build_cli_guide_pdf.py)
  add_test(NAME python_build_kicad_plugin_guide_pdf COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_build_kicad_plugin_guide_pdf.py)
  add_test(NAME python_build_ai_guide_pdf COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_build_ai_guide_pdf.py)
  # Source archives do not have a Git index.
  if(EXISTS "${PROJECT_SOURCE_DIR}/.git")
    add_test(NAME check_local_paths COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/check_local_paths.py")
  endif()
  # The agent briefs (AGENTS.md, CLAUDE.md) and docs/PLAN.md: links resolve, item statuses agree.
  add_test(NAME python_briefs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_briefs.py)
  add_test(NAME python_prompt_board_build COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_board_build.py)
  set_tests_properties(python_prompt_board_build PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_hig_a11y COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_hig_a11y_conformance.py)
  set_tests_properties(python_hig_a11y PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  # The counts, the order of work and the graph that tools/plan_graph.py writes from the plan's tables.
  add_test(NAME python_plan_graph COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_plan_graph.py)
  add_test(NAME python_qualification_graphs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_qualification_graphs.py)
  add_test(NAME python_gridless_extract COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gridless_replay_extract.py)
  add_test(NAME python_gridless_timing COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gridless_timing.py)
  add_test(NAME python_dev_dashboard COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_dev_dashboard.py)
  add_test(NAME python_via_protection COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_via_protection.py)
  add_test(NAME python_backdrill COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_backdrill.py)
  set_tests_properties(python_backdrill PROPERTIES ENVIRONMENT "KR_BACKDRILL=$<TARGET_FILE:kr_backdrill>")
  add_test(NAME python_reverse_path_evidence COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_reverse_path_evidence.py)
  # The summary script of the micro-optimisation sweep: its table is quoted in docs/PERFORMANCE.md.
  add_test(NAME python_micro_ab_summary COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_micro_ab_summary.py)
  # Plan item 32 remaining PC experiments prep: manifest, hoist patch, launcher logic (mocked, no router runs).
  add_test(NAME python_item32_prep COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item32_prep.py)
  add_test(NAME python_waffle_adapters COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_waffle_adapters.py)
  # The analysis script of the video single-thread profile: its tables are quoted in docs/PERFORMANCE.md.
  add_test(NAME python_video_profile COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_video_profile.py)
  # Check the archived item 12 screen against its saved evidence.
  add_test(NAME python_item12_stage1 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item12_stage1.py)
  # The analysis script of the plan item 12 disjoint-corridor upper-bound sweep.
  add_test(NAME python_corridor_bound COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_corridor_bound.py)
  # The workflows install KiCad from the package store, one pinned release, never from the PPA.
  add_test(NAME python_ci_kicad COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ci_kicad.py)
  add_test(NAME python_ci_python COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ci_python.py)
  set_tests_properties(python_ci_python PROPERTIES ENVIRONMENT "KR_CTEST_BUILD=${CMAKE_BINARY_DIR};KR_CTEST_CONFIG=$<CONFIG>")
  # Plan item 317: Linux aarch64 golden-session CI job, -ffp-contract=off and fourth-platform brief.
  add_test(NAME python_golden_aarch64 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_golden_aarch64.py)
  # The boards copied from KiCad Routing Tools (bench/corpus/krt) are as they were copied, each with
  # its origin and licence recorded, and their manifest is what tools/corpus.py reads.
  add_test(NAME python_corpus_krt COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_corpus_krt.py)
  # Item 132: pinned public large boards, licence and checksum verification, and rule/drill guards.
  add_test(NAME python_corpus_large COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_corpus_large.py)
  # Complex public KiCad 10 corpus: provenance, licences, SHA-256s, and screening table integrity.
  add_test(NAME python_corpus_complex COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_corpus_complex.py)
  add_test(NAME python_corpus_power COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_corpus_power.py)
  add_test(NAME python_em3d_validation COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_validation.py)
  set_tests_properties(python_em3d_validation PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Item 282: deterministic hard-region cutter, provenance hashes, and first record checks.
  add_test(NAME python_hard_regions COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_hard_regions.py)
  add_test(NAME python_copperhead COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_copperhead.py)
  set_tests_properties(python_copperhead PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>;KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # KRT DRC reproduction and reduced cause fixtures (roadmap steps 08/13); live KiCad checks run when available.
  add_test(NAME python_krt_drc_reproduction COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_krt_drc_reproduction.py)
  # Plan item 14 / roadmap step 24: recovered item-24 net-level evidence and license-safe fixture checks.
  add_test(NAME python_item14_evidence COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item14_evidence.py)
  # Step 09 (glasgow_revC terminal trace): analyzer, fixture and evidence consistency.
  add_test(NAME python_glasgow_trace COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_glasgow_trace.py)
  # Plan item 16 / roadmap step 26 prerequisite-independent prep: candidate ledger, synthetic via-pair/TH fixtures, geometry + native KiCad oracle.
  add_test(NAME python_item16_via_prep COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item16_via_prep.py)
  # Plan item 36 (pads off the board): the benchmark's count, tables, history page and gate. Its
  # live cases (KiCad's geometry against the router's) run where pcbnew imports and KR_ROUTER is set.
  add_test(NAME python_off_board COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_off_board.py)
  set_tests_properties(python_off_board PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # The plugin's live flow also runs when KiCad's Python module is importable by this
  # interpreter; otherwise those cases skip.
  add_test(NAME python_plugin COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_plugin.py)
  set_tests_properties(python_plugin PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # The IPC plugin with KiCad's API stood in for; the cases that use kicad-python's own
  # messages skip where it is not installed.
  add_test(NAME python_ipc_plugin COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ipc_plugin.py)
  add_test(NAME python_prompt_studio_ui COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_studio_ui.py)
  add_test(NAME python_prompt_rf_blocks COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_rf_blocks.py)
  add_test(NAME python_ordered_selection COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ordered_selection.py)
  # Plan item 278: draw a User.* guide path in the editor and route along it with corridor preview and departure reporting.
  add_test(NAME python_guide_path COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_guide_path.py)
  set_tests_properties(python_guide_path PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # tools/incremental_check.py; its live round trip runs where KiCad is importable, as above.
  add_test(NAME python_incremental COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_incremental.py)
  set_tests_properties(python_incremental PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Footprint copper and solder-mask graphic keepouts (step 15); live KiCad + router round trips
  # run where pcbnew, kicad-cli and KR_ROUTER are available (mandatory when KR_REQUIRE_LIVE=1).
  add_test(NAME python_graphic_keepouts COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_graphic_keepouts.py)
  set_tests_properties(python_graphic_keepouts PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_track_arcs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_track_arcs.py)
  set_tests_properties(python_track_arcs PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_concave_pad_dsn COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_concave_pad_dsn.py)
  set_tests_properties(python_concave_pad_dsn PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")

  # Plan item 361: KiCad finds no dangling track after a job with escape lanes.
  add_test(NAME python_escape_dangling COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_escape_dangling.py)
  set_tests_properties(python_escape_dangling PROPERTIES ENVIRONMENT
    "KR_ROUTER=$<TARGET_FILE:hyperroute>;KR_TESTS=$<TARGET_FILE:kr_tests>")

  # Plan item 231: the small copies of the rejected large-board regions.
  add_test(NAME python_large_board_regions COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_large_board_regions.py)
  set_tests_properties(python_large_board_regions PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Steps 08/14 (ulx3s): matched DRC identities and clean-room reproductions (live KiCad checks when available).
  add_test(NAME python_ulx3s_drc_repros COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ulx3s_drc_repros.py)
  # Check the phase ledger and reserve experiment against malformed and rejected captures.
  add_test(NAME python_budget_capture COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../bench/sweeps/2026-11-23_item39-budget-audit/test_capture.py)
  add_test(NAME python_budget_reserve COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../bench/sweeps/2026-11-23_item39-budget-audit/test_reserve.py)
  # Windows console-window suppression across tools/ and tools/hidden.py (skips off Windows).
  add_test(NAME python_hidden_windows COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_hidden_windows.py)
  # Plan item 50 (whole-net and independent pad-connection scorer, CopperBench assertions).
  add_test(NAME python_connectivity_score COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_connectivity_score.py)
  # Plan item 52 (changed-connectivity explanation at affected pads, trace linking, layer/via diffs).
  add_test(NAME python_connectivity_diff COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_connectivity_diff.py)
  # Plan item 63 (KiCad IPC route preview: copper diff, pad groups, DRC separation, Apply/Discard).
  add_test(NAME python_route_preview COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_route_preview.py)
  # Plan item 276 (per-job copper changes and Undo verification).
  add_test(NAME python_job_copper_diff COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_job_copper_diff.py)
  add_test(NAME python_route_preview_select COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_route_preview_select.py)
  add_test(NAME python_route_request_preview COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_route_request_preview.py)
  # Plan item 320 (Read-only copper provenance identification after a board reload).
  add_test(NAME python_reload_provenance COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_reload_provenance.py)
  # Plan item 59 / Step D4: offline differential-pair meander validation (no KiCad or network).
  add_test(NAME python_meander_validation COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_meander_validation.py)
  # Plan item 54 (held-out native KiCad corpus: dedupe, synthetic generator, manifest integrity, live eval).
  add_test(NAME python_heldout_corpus COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_heldout_corpus.py)
  set_tests_properties(python_heldout_corpus PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 281: reduce a failing board to a small case with generated names (no KiCad required).
  add_test(NAME python_reduce_case COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_reduce_case.py)
  set_tests_properties(python_reduce_case PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 62 (Selected-pad open explanation, shareable findings, stale revision check, native-fact verifier).
  add_test(NAME python_pad_explain COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_pad_explain.py)
  add_test(NAME python_npth_slot_edge_clearance COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_npth_slot_edge_clearance.py)
  set_tests_properties(python_npth_slot_edge_clearance PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_open_connection_locator COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_open_connection_locator.py)
  # Step S11: pass-by-pass negotiation tail pricing and marginal-yield stop-rule analysis (no KiCad required).
  add_test(NAME python_tail_pricing COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tail_pricing.py)
  # Plan item 181: sequential marginal-yield stop-rule replay on synthetic tiled video (no KiCad required).
  add_test(NAME python_tiled_yield COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tiled_yield.py)
  # Step R2 + Item 240: gridless window replay and free-angle open-connection classification.
  add_test(NAME python_gridless_window_replay COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gridless_window_replay.py)
  set_tests_properties(python_gridless_window_replay PROPERTIES ENVIRONMENT "KR_VERIFY_FIXTURE=$<TARGET_FILE:kr_verify_fixture>")
  # Step R1: conflict-graph replay over earlier negotiation paths (no KiCad required).
  add_test(NAME python_conflict_replay COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_conflict_replay.py)
  add_test(NAME python_ai_route_trace COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_route_trace.py)
  set_tests_properties(python_ai_route_trace PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_conflict_graph_replay COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_conflict_graph_replay.py)
  # Step R3: four offline cheap screens on saved runs (no KiCad required).
  add_test(NAME python_cheap_screens COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_cheap_screens.py)
  # Step MC4 (item 76): offline Read-Set TLS overlap replay screen (no KiCad required).
  add_test(NAME python_tls_replay COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tls_replay.py)
  # Items 17, 65, 68: automatic power planes live KiCad 10 zone refill & DRC verification.
  add_test(NAME python_power_planes COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_power_planes.py)
  set_tests_properties(python_power_planes PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Step W2 (item 17): IPC-2152 current-to-width calibration and empirical fit underestimate audit (no KiCad required).
  add_test(NAME python_current_sizing COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_current_sizing.py)
  # Zero-SWIG selective-color SVG/HTML visual PCB audit & before/after copper diff report tool.
  add_test(NAME python_visual_report COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_visual_report.py)
  add_test(NAME python_assembly_checklist COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_assembly_checklist.py)
  set_tests_properties(python_assembly_checklist PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 323: offline before and after route pictures workflow and tool.
  add_test(NAME python_route_pictures COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_route_pictures.py)
  set_tests_properties(python_route_pictures PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Item 277: review record for each routed board (the live case needs KiCad).
  add_test(NAME python_review_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_review_record.py)
  set_tests_properties(python_review_record PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_review_time_study COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_review_time_study.py)
  add_test(NAME python_interface_diff COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_interface_diff.py)
  set_tests_properties(python_interface_diff PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_review_anchors COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_review_anchors.py)
  add_test(NAME python_fab_rules COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_fab_rules.py)
  add_test(NAME python_fab_outline COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_fab_outline.py)
  add_test(NAME python_gerber_netlist_cert COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gerber_netlist_cert.py)
  set_tests_properties(python_gerber_netlist_cert PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_gerber_view COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gerber_view.py)
  set_tests_properties(python_gerber_view PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_aperture_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_aperture_check.py)
  set_tests_properties(python_aperture_check PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_plugin_ai_copilot COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_plugin_ai_copilot.py)
  set_tests_properties(python_plugin_ai_copilot PROPERTIES ENVIRONMENT
    "KR_COPILOT_WORKER=$<TARGET_FILE:hyperroute-ai-worker>")
  # Plan item 72 (PR 2): KiCad IPC plugin 8-tab headless state, settings persistence, JSON plan & preview integration.
  add_test(NAME python_plugin_tabs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_plugin_tabs.py)
  set_tests_properties(python_plugin_tabs PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_assembly_variant COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_assembly_variant.py)
  set_tests_properties(python_assembly_variant PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_positions COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_pick_and_place.py)
  set_tests_properties(python_positions PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_panel_build COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_panel_build.py)
  add_test(NAME python_native_board_checks COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/python/test_native_board_checks.py $<TARGET_FILE:fuzz_kicad_pcb>)
  add_test(NAME python_operating_power COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_operating_power.py)
  set_tests_properties(python_operating_power PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  # Plan item 65 (PR 3): 29-board native .kicad_pcb lossless round-trip, silkscreen, DRC & DSN parity.
  # Offline cases + 21-board KRT corpus lossless checks + C++ kr_tests cross-check run under CTest;
  # live 29-board KiCad 10.0.8 DRC & DSN parity runs when KiCad + demos are installed (mandatory
  # under KR_REQUIRE_LIVE=1 in `.github/workflows/ci.yml`'s `kicad-roundtrip` job).
  add_test(NAME python_native_roundtrip COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_native_roundtrip.py)
  set_tests_properties(python_native_roundtrip PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  # Plan item 43 (Step T2 PR 1): part data lookup, provenance, deterministic cache & audit helper (mocked, no network).
  add_test(NAME python_part_data_fetch COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_part_data_fetch.py)
  add_test(NAME python_part_evidence_compare COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_part_evidence_compare.py)
  add_test(NAME python_part_alternatives COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_part_alternatives.py)
  add_test(NAME python_ai_part_class_suggest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_part_class_suggest.py)
  add_test(NAME python_datasheet_claim_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_datasheet_claim_check.py)
  add_test(NAME python_part_archive_import COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_part_archive_import.py)
  add_test(NAME python_layout_template COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_layout_template.py)
  add_test(NAME python_physics_verify_matrix COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_physics_verify_matrix.py)
  add_test(NAME python_em3d_openems COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_openems.py)
  # Plan item 326: zone cutouts compared with KiCad DRC, zone fill and the DSN of pcbnew.
  add_test(NAME python_zone_cutouts COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_zone_cutouts.py)
  set_tests_properties(python_zone_cutouts PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 325: exact integer check of saved zone fills before DC results.
  add_test(NAME python_zone_fill_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_zone_fill_check.py)
  set_tests_properties(python_zone_fill_check PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 359: protected area routing, generated pours, and KiCad 10.0.9 DRC.
  add_test(NAME python_protected_areas COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_protected_areas.py)
  set_tests_properties(python_protected_areas PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Step P4 (item 18): SWIG-free harness (pure-Python + kicad-cli, no import pcbnew).
  add_test(NAME python_no_swig_harness COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_no_swig_harness.py)
  # Plan item 371: geometric DSN comparator and KiCad 10.0.9 pad-corner parity.
  add_test(NAME python_dsn_compare COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_dsn_compare.py)
  add_test(NAME python_outline_shapes COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_outline_shapes.py)
  set_tests_properties(python_outline_shapes PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  set_tests_properties(python_no_swig_harness PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 198: schematic-to-board parity and schema-version pre-flight checks.
  add_test(NAME python_schematic_parity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_schematic_parity.py)
  add_executable(kr_sheet_plot_scene sheet_plot_scene.cpp)
  kr_link_core(kr_sheet_plot_scene)
  add_test(NAME python_sheet_plot_compare COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_sheet_plot_compare.py)
  set_tests_properties(python_sheet_plot_compare PROPERTIES ENVIRONMENT "KR_SHEET_SCENE=$<TARGET_FILE:kr_sheet_plot_scene>")
  add_test(NAME python_design_block COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_design_block.py)
  set_tests_properties(python_design_block PROPERTIES ENVIRONMENT "KR_BLOCK_CHECK=$<TARGET_FILE:kr_block_check>")
  add_test(NAME python_library_snapshot COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_library_snapshot.py)
  set_tests_properties(python_library_snapshot PROPERTIES ENVIRONMENT "KR_PIN_TABLE=$<TARGET_FILE:kr_pin_table>")
  add_test(NAME python_project_save_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_project_save_check.py)
  add_test(NAME python_design_snapshots COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_design_snapshots.py)
  add_test(NAME python_semantic_design_merge COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_semantic_design_merge.py)
  # Plan item 260: swap change record, inverse revert, (was_is ...), and live KiCad 10.0.9 netlist parity.
  add_test(NAME python_swap_change_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_swap_change_record.py)
  set_tests_properties(python_swap_change_record PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 400: programmatic KiCad 10 schematic authoring, lossless editing, and board sync.
  add_test(NAME python_schematic_writer COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_schematic_writer.py)
  set_tests_properties(python_schematic_writer PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_single_side COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_single_side.py)
  set_tests_properties(python_single_side PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 61: zero-SWIG placement-alternative scorer via actual routing and KiCad DRC.
  add_test(NAME python_floorplan_signals COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_floorplan_signals.py)
  set_tests_properties(python_floorplan_signals PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_region_agreement COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_region_agreement.py)
  set_tests_properties(python_region_agreement PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")

  add_test(NAME python_placement_eval COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_placement_eval.py)
  # Plan item 182: zero-SWIG optional routing mode and audit verdict qualification harness.
  add_test(NAME python_qualify_optional_modes COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_qualify_optional_modes.py)
  set_tests_properties(python_placement_eval PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 190: Gerber width-eroded connectivity, hole-class rules, surcharges, and 5-mutation self-test.
  add_test(NAME python_fab_sliver_190 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_fab_sliver_190.py)
  set_tests_properties(python_fab_sliver_190 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 115: Copperhead parity capabilities on placement, plane, audit, plan, and corpus modules.
  add_test(NAME python_layout_checks_115 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_layout_checks_115.py)
  set_tests_properties(python_layout_checks_115 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 178: eight-demo missing and full placement scorer.
  add_test(NAME python_demo_placement_178 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_demo_placement_178.py)
  add_test(NAME python_net_weight_sweep COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_net_weight_sweep.py)
  set_tests_properties(python_demo_placement_178 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 332: KiCad gap rules and the gap and grid options of the placer.
  add_test(NAME python_placement_rules_332 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_placement_rules_332.py)
  set_tests_properties(python_placement_rules_332 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 348: KiCad placement rule areas as block regions and live KiCad 10.0.9 agreement.
  add_test(NAME python_placement_rule_areas_348 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_placement_rule_areas_348.py)
  set_tests_properties(python_placement_rule_areas_348 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 328: decoupling capacitors at the supply pins of the USB-C board.
  add_test(NAME python_decoupling_placement_328 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_decoupling_placement_328.py)
  set_tests_properties(python_decoupling_placement_328 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 126: kicad-pcb-workflow parity checks, survey group tables, zone DRC localization, editor lock.
  add_test(NAME python_board_workflow_checks_126 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_board_workflow_checks_126.py)
  set_tests_properties(python_board_workflow_checks_126 PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 195: ordered repeated-channel placement macros and routed wirelength comparison.
  add_test(NAME python_channel_arrays COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_channel_arrays.py)
  set_tests_properties(python_channel_arrays PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_ai_e2e_hardware_qa COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_e2e_hardware_qa.py)
  # Plan item 184: external read-only layout benchmark adapter for ai-pcb-layout-boards (offline stubs).
  add_test(NAME python_ai_layout_bench COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_layout_bench.py)
  # Plan item 185: gpuroute integration and external-router backend provenance.
  add_test(NAME python_gpuroute_harness COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gpuroute_harness.py)
  # Plan item 238: Topola and GridLess adapters, build/crash/time-limit separation, and repeatability.
  add_test(NAME python_other_routers_238 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_other_routers_238.py)
  # Plan item 495: external Kelvin adapter, rule/source guards, network isolation, and status classification.
  add_test(NAME python_kelvin_adapter COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_kelvin_adapter.py)
  add_test(NAME python_em3d_palace_floquet COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_palace_floquet.py)
  add_test(NAME python_em3d_palace COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_palace.py)
  add_test(NAME python_em3d_palace_waveport COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_palace_waveport.py)
  add_test(NAME python_em3d_field_dump COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_field_dump.py)
  add_test(NAME python_em3d_bent_flex COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_bent_flex.py)
  add_test(NAME python_topor_lite_adapter COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_topor_lite_adapter.py)
  # Plan item 128: offline Kill-gate audit of Item 127's continuous-geometry pad-access ledger.
  add_test(NAME python_item128_access_patterns COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item128_access_patterns.py)
  # Plan item 148: the verdict of the overhead script. A loss of 50% must not pass.
  add_test(NAME python_item148_overhead COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item148_overhead.py)
  # Plan item 183: historical KRT connection losses traced by physical pad.
  add_test(NAME python_item183_krt_losses COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item183_krt_losses.py)
  # Plan item 227: the classes of the designer copper, checked by the exact verifier.
  add_test(NAME python_designer_replay COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_designer_replay.py)
  set_tests_properties(python_designer_replay PROPERTIES ENVIRONMENT "KR_VERIFY_FIXTURE=$<TARGET_FILE:kr_verify_fixture>")
  # Plan item 310: a second netlist checker (KLayout on Gerber and drill files). The cases that need
  # klayout skip without it and run in `.github/workflows/netlist-gate.yml`.
  add_test(NAME python_netlist_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_netlist_check.py)
  add_test(NAME python_cable_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_cable_check.py)
  set_tests_properties(python_cable_check PROPERTIES ENVIRONMENT
    "KR_ROUTER=$<TARGET_FILE:hyperroute>;KR_HARNESS_CUT_LIST=$<TARGET_FILE:kr_harness_cut_list>")
  add_test(NAME python_multiboard COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_multiboard.py)
  set_tests_properties(python_multiboard PROPERTIES ENVIRONMENT
    "KR_ROUTER=$<TARGET_FILE:hyperroute>;KR_MULTIBOARD=$<TARGET_FILE:kr_multiboard>")
  add_test(NAME python_cable_assembly COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_cable_assembly.py)
  set_tests_properties(python_cable_assembly PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 131: 29-board KiCad 10.0.9 bus lane-order sweep evidence and kill-gate check.
  add_test(NAME python_bus_lane_orders_sweep COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_bus_lane_orders_sweep.py)
  # Plan item 270: release package manifest and lost-intent refusal.
  target_sources(kr_tests PRIVATE test_mfg_package_export.cpp)
  set_property(SOURCE test_mfg_package_export.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "KR_RUNNER_PYTHON=\"${Python3_EXECUTABLE}\"")
  add_test(NAME python_mfg_package COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_mfg_package.py)
  add_test(NAME python_release_manifest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_release_manifest.py)
  set_tests_properties(python_release_manifest PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_release_jobset COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_release_jobset.py)
  set_tests_properties(python_release_jobset PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 127: filed continuous-geometry pad-access ledger checks.
  add_test(NAME python_pad_access_ledger COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_pad_access_ledger.py)
  # Plan item 244: free-angle segments (10 angles) and 3 arcs across SES, KiCad PCB, and Gerber.
  add_test(NAME python_free_angle_formats COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_free_angle_formats.py)
  set_tests_properties(python_free_angle_formats PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  add_test(NAME python_topology_lock COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_topology_lock.py)
  set_tests_properties(python_topology_lock PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  add_test(NAME python_auto_part_move COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_auto_part_move.py)
  set_tests_properties(python_auto_part_move PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  # Plan item 243: checked tangent arc fillets round trip through KiCad 10.0.9 (native arcs and SES chords).
  add_test(NAME python_arc_fillets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_arc_fillets.py)
  set_tests_properties(python_arc_fillets PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Offline unit tests for the tscircuit autorouter bridge.
  add_test(NAME python_tscircuit_bridge COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tscircuit_bridge.py)
  # Plan item 286: offline workflow, trace parser and dependency list checks (no KiCad required).
  add_test(NAME python_service_isolation COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_service_isolation.py)
  add_test(NAME python_distributor_stock COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_distributor_stock.py)
  add_test(NAME python_offline COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_offline.py)
  # Plan item 493: EasyEDA Standard offline zero-network verification and CLI report checks.
  add_test(NAME python_easyeda_offline COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_easyeda_offline.py)
  set_tests_properties(python_easyeda_offline PROPERTIES ENVIRONMENT
    "KR_ROUTER=$<TARGET_FILE:hyperroute>;KR_TESTS=$<TARGET_FILE:kr_tests>")
  # Plan item 287: first-run tutorial with three example projects (hashes, opens, --explain-unrouted, live KiCad DRC).
  add_test(NAME python_tutorial COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tutorial.py)
  set_tests_properties(python_tutorial PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_prompt_to_pcb COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_to_pcb.py)
  set_tests_properties(python_prompt_to_pcb PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_prompt_end_to_end COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_end_to_end.py)
  set_tests_properties(python_prompt_end_to_end PROPERTIES TIMEOUT 600 ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 283: repeatable benchmark records and byte-identical session verification.
  add_test(NAME python_bench_repeat COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_bench_repeat.py)
  set_tests_properties(python_bench_repeat PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 309: three declaration orders for KiCad, Altium, and Allegro native inputs.
  add_test(NAME python_native_declaration_order COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_native_declaration_order.py)
  set_tests_properties(python_native_declaration_order PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_check_diff_pairs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_check_diff_pairs.py)
  set_tests_properties(python_check_diff_pairs PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 248: compare HyperRoute surface creepage checks with KiCad 10.0.9 DRC at each limit.
  add_test(NAME python_creepage_kicad_compare COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_creepage_kicad_compare.py)
  set_tests_properties(python_creepage_kicad_compare PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 562: offline PyPEEC adapter and optional live loop checks.
  add_test(NAME python_em3d_pypeec COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_pypeec.py)
  # Plan item 316: deterministic release packaging, comparator, and workflow contract checks.
  add_test(NAME python_reproducible_release COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_reproducible_release.py)
  add_test(NAME python_package_gui_release COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_package_gui_release.py)
  add_test(NAME python_pcm_release COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_pcm_release.py)
  set_tests_properties(python_reproducible_release PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_brand_assets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_brand_assets.py)
  # Anti-drift check: 100% of CLI options in src/cli.cpp appear in src/gui_options.cpp.
  add_test(NAME python_gui_options COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gui_options.py)
  # Plan item 385: live KiCad 10.0.9 checks for connectivity and plane window handling.
  add_test(NAME python_item385_kicad COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item385_kicad.py)
  set_tests_properties(python_item385_kicad PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_item396_kicad COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item396_kicad.py)
  set_tests_properties(python_item396_kicad PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 401: parametric IPC-7351 footprint generation verified against KiCad 10.0.9 DRC and Item 197.
  add_test(NAME python_model_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_model_check.py)
  add_test(NAME python_package_3d COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_package_3d.py)
  set_tests_properties(python_package_3d PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_footprint_gen COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_footprint_gen.py)
  set_tests_properties(python_footprint_gen PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  # Plan item 409: read-only local MCP server, bounded design queries and claim verification.
  add_test(NAME python_design_query_mcp COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_design_query_mcp.py)
  add_test(NAME python_ai_answer_evidence COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_answer_evidence.py)
  add_test(NAME python_blender_assembly_export COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_blender_assembly_export.py)
  add_test(NAME python_fab_compare_converted COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_fab_compare_converted.py)
  set_tests_properties(python_fab_compare_converted PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_gerber_freshness COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gerber_freshness.py)
  set_tests_properties(python_gerber_freshness PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_gerber_pad_locator COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_gerber_pad_locator.py)
  set_tests_properties(python_gerber_pad_locator PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_git_history_trace COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_git_history_trace.py)
  add_test(NAME python_kouroute_bench COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_kouroute_bench.py)
  add_test(NAME python_circuit_memory COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_circuit_memory.py)
  add_test(NAME python_ai_hybrid_retrieval COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_hybrid_retrieval.py)
  add_test(NAME python_prompt_schematic COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_schematic.py)
  add_test(NAME python_ai_dpo_synthetic COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_dpo_synthetic.py)
  set_tests_properties(python_ai_dpo_synthetic PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_hrpack_registry COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_hrpack_registry.py)
  add_test(NAME python_ai_model_pack COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_model_pack.py)
  add_test(NAME python_native_chain_copy COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_native_chain_copy.py)
  set_tests_properties(python_native_chain_copy PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  # Plan item 408: four-layer named xSignal tuning, audit, and live KiCad 10.0.9 DRC check.
  add_test(NAME python_xsignal_kicad COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_xsignal_kicad.py)
  set_tests_properties(python_xsignal_kicad PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_local_circuit_llm COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_local_circuit_llm.py)
  add_test(NAME python_prompt_spec COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_spec.py)
  add_test(NAME python_prompt_ai_translator COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_prompt_ai_translator.py)
  add_test(NAME python_local_certification COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_local_certification.py)
  set_tests_properties(python_local_certification PROPERTIES ENVIRONMENT "KR_LOCAL_CHECK=$<TARGET_FILE:kr_local_board_check>")
  add_test(NAME python_local_circuit_eval COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_local_circuit_eval.py)
  set_tests_properties(python_local_circuit_eval PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  add_test(NAME python_ai_moe_kv_bench COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_moe_kv_bench.py)
  add_test(NAME python_ai_release_dossier COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_release_dossier.py)
  add_test(NAME python_studio_render_hub COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_studio_render_hub.py)
  add_test(NAME python_hyperroute_mcp_server COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_hyperroute_mcp_server.py)
  add_test(NAME python_easyeda_to_kicad COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_easyeda_to_kicad.py)
  set_tests_properties(python_easyeda_to_kicad PROPERTIES ENVIRONMENT "KR_EASYEDA_CONVERTER=$<TARGET_FILE:kr_easyeda_to_kicad>")
  add_test(NAME python_ai_model_qualify COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_model_qualify.py)
  set_tests_properties(python_ai_model_qualify PROPERTIES ENVIRONMENT "KR_TESTS=$<TARGET_FILE:kr_tests>")
  add_test(NAME python_ai_rlvr_distill COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_rlvr_distill.py)
  add_test(NAME python_ai_lora_trainer COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ai_lora_trainer.py)
  add_test(NAME python_local_circuit_coreml COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_local_circuit_coreml.py)
  add_test(NAME python_local_circuit_gpu COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_local_circuit_gpu.py)
  add_test(NAME python_local_circuit_runtime COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_local_circuit_runtime.py)
  add_test(NAME python_demo_open_ledger COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_demo_open_ledger.py)
  add_test(NAME python_drc_physical_compare COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_drc_physical_compare.py)
  add_test(NAME python_em3d_bem COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_bem.py)
  add_test(NAME python_item137_macos_release_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item137_macos_release_record.py)
  add_test(NAME python_item137_windows_release_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item137_windows_release_record.py)
  add_test(NAME python_item261_m4pro_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item261_m4pro_record.py)
  add_test(NAME python_item546_m4pro_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item546_m4pro_record.py)
  add_test(NAME python_m4pro_items_321_323_96_macos14 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_m4pro_items_321_323_96_macos14.py)
  add_test(NAME python_multiphysics_eval COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_multiphysics_eval.py)
  add_test(NAME python_package_macos_ai_runtime COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_package_macos_ai_runtime.py)
  add_test(NAME python_phase_cu_mobile_hub COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_phase_cu_mobile_hub.py)
  add_test(NAME python_pyhyperem COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_pyhyperem.py)
  set_tests_properties(python_pyhyperem PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_verify_items_587_588_live_llm COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_verify_items_587_588_live_llm.py)
  add_test(NAME python_drc_defect_parity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_drc_defect_parity.py)
  set_tests_properties(python_drc_defect_parity PROPERTIES ENVIRONMENT "KR_LOCAL_CHECK=$<TARGET_FILE:kr_local_board_check>")
  add_test(NAME python_dsn_board_min_enforcer COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_dsn_board_min_enforcer.py)
  add_test(NAME python_em3d_palace_amr COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_palace_amr.py)
  add_test(NAME python_em3d_palace_parallel COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_palace_parallel.py)
  add_test(NAME python_em3d_palace_eigenmode COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_em3d_palace_eigenmode.py)
  add_test(NAME python_item137_linux_release_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item137_linux_release_record.py)
  add_test(NAME python_item137_prompt_bundle_and_tutorial COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item137_prompt_bundle_and_tutorial.py)
  add_test(NAME python_item171_live_zone_undo COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item171_live_zone_undo.py)
  add_test(NAME python_item405_intel_spice_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item405_intel_spice_record.py)
  add_test(NAME python_item820_plugin_mcp_parity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item820_plugin_mcp_parity.py)
  add_test(NAME python_item92_live_hidpi_tabs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item92_live_hidpi_tabs.py)
  add_test(NAME python_items_280_279_291_records COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_items_280_279_291_records.py)
  add_test(NAME python_package_linux_ai_runtime COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_package_linux_ai_runtime.py)
  add_test(NAME python_phase_cx_p0_live_mcp COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_phase_cx_p0_live_mcp.py)
  add_test(NAME python_route_selected_region COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_route_selected_region.py)
  set_tests_properties(python_route_selected_region PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_select_v03_defaults COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_select_v03_defaults.py)
  add_test(NAME python_tscircuit_circuit_json COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tscircuit_circuit_json.py)
  set_tests_properties(python_tscircuit_circuit_json PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
  add_test(NAME python_verify_large_boards_item232 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_verify_large_boards_item232.py)
  add_test(NAME python_item137_m1max_macos_release_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item137_m1max_macos_release_record.py)
  add_test(NAME python_item146_m1max_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item146_m1max_record.py)
  add_test(NAME python_item217_m1max_placer_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item217_m1max_placer_record.py)
  add_test(NAME python_item257_249_records COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item257_249_records.py)
  add_test(NAME python_item283_m1max_repeat_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item283_m1max_repeat_record.py)
  add_test(NAME python_m1max_19complex_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_m1max_19complex_record.py)
  add_test(NAME python_ub5_items_81_82_298_232_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_ub5_items_81_82_298_232_record.py)
  add_test(NAME python_item135_sealed_eval_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item135_sealed_eval_record.py)
  add_test(NAME python_item225_sealed_eval_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item225_sealed_eval_record.py)
  add_test(NAME python_item146_x86_64_record COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_item146_x86_64_record.py)
  add_test(NAME python_hrjob COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_hrjob.py)
  set_tests_properties(python_hrjob PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>;KR_HRJOB=$<TARGET_FILE:kr_hrjob>")
  add_test(NAME python_bench_script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_bench_script.py)
  add_test(NAME python_scale_46k_study COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_scale_46k_study.py)
  foreach(backend vulkan cuda)
    if(TARGET kr_advice_${backend})
      string(TOUPPER "${backend}" unit)
      set_property(TEST python_local_circuit_gpu APPEND PROPERTY ENVIRONMENT
        "KR_ADVICE_${unit}=$<TARGET_FILE:kr_advice_${backend}>")
    endif()
  endforeach()
endif()
