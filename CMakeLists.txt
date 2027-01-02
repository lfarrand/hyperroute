cmake_minimum_required(VERSION 3.20)
project(hyperroute VERSION 0.1.0 DESCRIPTION "HyperRoute: hyper-accelerated heterogeneous routing for KiCad" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KR_BUILD_TESTS "Build unit tests (fetches Catch2 if not installed)" ON)
option(KR_BUILD_PYTHON "Build the optional hyperroute Python module" OFF)
option(KR_BUILD_GUI "Build the native C++ desktop GUI (hyperroute-gui)" OFF)
option(KR_NATIVE_GPU "Build the experimental native GPU router and vendor modules (plan item 19)" OFF)
option(KR_GPU_ESCAPE_MACROS "Enable HIP advice for the BGA escape planner (gfx1201)" OFF)
option(KR_GPU2_SCREEN "Build the synthetic BGA screen for the RX 9070 XT (item 84)" OFF)
option(KR_ENABLE_GPU_MIS_HIP "Build optional HIP GPU MIS and fixed-point scoring backend for RX 9070 XT (item 83)" OFF)
option(KR_COVERAGE "Instrument for coverage (GCC/Clang)" OFF)
option(KR_WERROR "Treat warnings as errors" OFF)
# Item 831 did not clear the timing gate. Keep the candidate out of release builds.
option(KR_APPLE_CPU_TRIAL "Test Arm64 worker alignment and Apple CPU kernels (item 831)" OFF)
set(KR_NEON_DEFAULT OFF)
if(KR_APPLE_CPU_TRIAL)
  if((APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES "(^|;)arm64($|;)") OR
     (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|ARM64|aarch64)$"))
    set(KR_NEON_DEFAULT ON)
  endif()
endif()
option(KR_EXACT_SIMD_NEON "Use Arm64 NEON for exact clearance and raster checks" ${KR_NEON_DEFAULT})
option(KR_FUZZ "Build the libFuzzer harness (Clang only)" OFF)
option(KR_REPRODUCIBLE_BUILD "Use deterministic compiler and linker flags for reproducible binaries" OFF)
# Plan item 32: build experiments that must leave every route as it is. None is part of the
# default build, and none is a recommendation until docs/PERFORMANCE.md says so.
option(KR_MIMALLOC "Link mimalloc for operator new and delete in the hyperroute program (fetches mimalloc)" OFF)
option(KR_LTO "Link-time optimisation of the library and the program" OFF)
set(KR_PGO "OFF" CACHE STRING "Profile-guided build: OFF, GENERATE (instrumented) or USE (optimised from KR_PGO_DATA)")
set_property(CACHE KR_PGO PROPERTY STRINGS OFF GENERATE USE)
set(KR_PGO_DATA "" CACHE PATH
    "GENERATE: where the instrumented program writes its profile (a directory; MSVC: the .pgd file). USE: the merged .profdata (Clang), the directory of .gcda files (GCC) or the .pgd file (MSVC)")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(kr_core STATIC
  src/sexpr.cpp
  src/geometry.cpp
  src/exact_geometry.cpp
  src/free_angle_window.cpp
  src/conflict_path_preview.cpp
  src/complete_draft_preview.cpp
  src/drc_defect_check.cpp
  src/drc_refill_repair.cpp
  src/board.cpp
  src/board_input.cpp
  src/native_board_model.cpp
  src/cross_format.cpp
  src/allegro_reader.cpp
  src/allegro_writer.cpp
  src/eagle_reader.cpp
  src/altium_reader.cpp
  src/altium_writer.cpp
  src/gerber_netlist_cert.cpp
  src/ipc_d356a.cpp
  src/easyeda_reader.cpp
  src/easyeda_pro_reader.cpp
  src/easyeda_project_converter.cpp
  src/gerber_reader.cpp
  src/gerber_x3.cpp
  src/aperture_check.cpp
  src/non_pad_aperture_verify.cpp
  src/gerber_view.cpp
  src/gerber_zip.hpp
  src/pour_cost.cpp
  src/via_spans.cpp
  src/hdi_lamination.cpp
  src/via_stubs.cpp
  src/via_transition_synth.cpp
  src/backdrill.cpp
  src/via_span_congestion.cpp
  src/via_protection.cpp
  src/dsn_reader.cpp
  src/field_mesh.cpp
  src/fdtd_cpu.cpp
  src/fdtd_accel.cpp
  src/fdtd_port.cpp
  src/fdtd_uncertainty.cpp
  src/fdtd_multiport_tdr.cpp
  src/fdtd_radiation.cpp
  src/mimo_coexistence.cpp
  src/sar_prescreen.cpp
  src/fdtd_matching.cpp
  src/rf_matching_synth.cpp
  src/antenna_coopt.cpp
  src/fdtd_checkpoint.cpp
  src/fdtd_multiport_tdr.cpp
  src/fdtd_discontinuity_extract.cpp
  src/kicad_pcb.cpp
  src/circuit_json_io.cpp
  src/hr_format.cpp
  src/legacy_ascii_pcb_import.cpp
  src/zone_polygon_editor.cpp
  src/kicad_pcb_stream.cpp
  src/zone_refill_preview.cpp
  src/schematic_writer.cpp
  src/schematic_harnesses.cpp
  src/external_schematic_import.cpp
  src/design_block.cpp
  src/schematic_arrange.cpp
  src/schematic_editor.cpp
  src/sync_sch_pcb_workflow.cpp
  src/select_similar.cpp
  src/circuit_advisor_bridge.cpp
  src/ai_answer_verifier.cpp
  src/ai_remediation_loop.cpp
  src/ai_provenance_ledger.cpp
  src/ai_autofix_studio_bridge.cpp
  src/ai_tool_reasoning_loop.cpp
  src/ai_copilot_controller.cpp
  src/ai_project_memory.cpp
  src/ai_bom_datasheet_indexer.cpp
  src/ai_vlm_board_critique.cpp
  src/ai_house_style_learner.cpp
  src/ai_ambient_coach.cpp
  src/ai_hrpack_bundle.cpp
  src/ai_prompt_refiner.cpp
  src/ai_first_run_qa.cpp
  src/ai_spatial_tools.cpp
  src/ai_engineering_workflows.cpp
  src/ai_watch_review_pack.cpp
  src/order_file_gate.cpp
  src/ai_schematic_copilot.cpp
  src/library_mech_audit.cpp
  src/part_library_workflow.cpp
  src/idx_exchange.cpp
  src/idx_review.cpp
  src/mcad_interactive_bridge.cpp
  src/plug_cable_transit.cpp
  src/harness_cut_list.cpp
  src/harness_3d_router.cpp
  src/cable_shield_audit.cpp
  src/harness_nailboard.cpp
  src/multiboard.cpp
  src/package_codesign.cpp
  src/adaptive_rdl_lithography.cpp
  src/multiboard_eco_prop.cpp
  src/multi_layout_project.cpp
  src/schematic_lint.cpp
  src/schematic_lod.cpp
  src/dru_rules.cpp
  src/rule_query.cpp
  src/mcu_cosim_bridge.cpp
  src/hole_spacing_scope.cpp
  src/rule_area_editor.cpp
  src/operating_power.cpp
  src/placement_io.cpp
  src/placement_rules.cpp
  src/placement_reuse.cpp
  src/diff_pair_router.cpp
  src/diff_pair_concentric.cpp
  src/diff_pair_inspector.cpp
  src/antenna_detuning.cpp
  src/fiber_weave.cpp
  include/kr/antenna_tee_audit.hpp
  src/antenna_tee_audit.cpp
  src/antenna_feed_audit.cpp
  src/antenna_intent.cpp
  src/antenna_placement.cpp
  src/discrete_antenna_assembly.cpp
  src/diff_channel_audit.cpp
  src/protection_audit.cpp
  src/reliability_preflight_audit.cpp
  src/ground_join_audit.cpp
  src/rigid_flex_audit.cpp
  src/rigid_flex_folds.cpp
  src/rigid_flex_fold.cpp
  src/diff_pair_tuner.cpp
  src/current_sizing.cpp
  src/current_infer.cpp
  src/part_data.cpp
  src/board_cavities_inlays.cpp
  src/parts_db_binding.cpp
  src/thermal_airflow.cpp
  src/ecxml_thermal_cfd.cpp
  src/thermal_contacts.cpp
  src/solder_thermal_jumper_audit.cpp
  src/interval_verify.cpp
  src/thermal_dc.cpp
  src/physics_revision_diff.cpp
  src/thermal_validation.cpp
  src/board_reliability_mech.cpp
  src/dc_cases.cpp
  src/dc_drop_bottleneck.cpp
  src/pin_voltage_limits.cpp
  src/passive_ratings.cpp
  src/component_derating.cpp
  src/fuse_copper_footprint_audit.cpp
  src/pdn_impedance.cpp
  src/decap_optimizer.cpp
  src/mlcc_impedance.cpp
  src/mlcc_ripple_loss.cpp
  src/pdn_cavity.cpp
  src/mlcc_charge.cpp
  src/via_current.cpp
  src/vmin_signoff.cpp
  src/sense_tap.cpp
  src/bypass_reserve.cpp
  src/xsignal.cpp
  src/length_match.cpp
  src/strobe_offset_match.cpp
  src/protocol_compliance.cpp
  src/trapezoid_serpentine.cpp
  src/movable_fills.cpp
  src/channel_arrays.cpp
  src/connector_edges.cpp
  src/connector_pin_function_audit.cpp
  src/gpu_placer.cpp
  src/legalize_runs.cpp
  src/placer.cpp
  src/ai_placement_proposer.cpp
  src/two_sided_groups.cpp
  src/mirrored_groups.cpp
  src/placement_crossing_cost.cpp
  src/semantic_silkscreen.cpp
  src/text_collision_audit.cpp
  src/fab_drawings.cpp
  src/workbench_output_job_studio.cpp
  src/output_job_controller.cpp
  src/fab_padstack.cpp
  src/footprint_gen.cpp
  src/package_3d.cpp
  src/parametric_enclosure.cpp
  src/enclosure_code_mode.cpp
  src/antipad_sliver_audit.cpp
  src/parallel_runs.cpp
  src/tool_access_audit.cpp
  src/regulator_feedback.cpp
  src/cold_board_bringup_audit.cpp
  src/open_pin_audit.cpp
  src/finding_groups.cpp
  src/finding_order.cpp
  src/finding_page.cpp
  src/assembly_variant.cpp
  src/variant_i2c_startup_audit.cpp
  src/compliance_audit.cpp
  src/eco_reqif_governance.cpp
  src/plm_bom_reconcile.cpp
  src/variant_cost.cpp
  src/assembly_stock.cpp
  src/where_used_eol.cpp
  src/pick_and_place_audit.cpp
  src/nozzle_pickup_audit.cpp
  src/supplier_placement.cpp
  src/supplier_dfm_loop.cpp
  src/passive_entry_audit.cpp
  src/dfa_solder_audit.cpp
  src/live_process_rules.cpp
  src/stencil_tooling.cpp
  src/tooling_fixture_replay.cpp
  src/assembler_gap_audit.cpp
  src/assembly_placement_audit.cpp
  src/axi_xray_dose_audit.cpp
  src/msl_reflow_audit.cpp
  src/sensor_process_step_audit.cpp
  src/msl_lot_xray_planner.cpp
  src/smt_feeder_planner.cpp
  src/part_heights.cpp
  src/test_access_audit.cpp
  src/probe_instrument_audit.cpp
  src/bsdl.cpp
  src/boundary_scan_ict_proof.cpp
  src/dft_coverage.cpp
  src/bond_burial_gate.cpp
  src/fmeda_safety.cpp
  src/test_program_gen.cpp
  src/test_point_inserter.cpp
  src/prog_recovery_access.cpp
  src/commutation_loop.cpp
  src/emc_audit.cpp
  src/shell_esd_audit.hpp
  src/shell_esd_audit.cpp
  src/rf_regulatory_ota.cpp
  src/emc_system_receiver.cpp
  src/panel.cpp
  src/panel_packing_opt.cpp
  src/board_audit.cpp
  src/signal_boundary_audit.cpp
  src/outline_shapes.cpp
  src/fab_price_tier.cpp
  src/workbench_palette_drawer.cpp
  src/command_predictor.cpp
  src/fab_profile_audit.cpp
  src/dual_limit_drc.cpp
  src/factory_process_dfm.cpp
  src/fab_weight_mask_rules.cpp
  src/fab_margin_route.cpp
  src/fab_profile_conditions.cpp
  src/fab_board_limits.cpp
  src/finding_witness.cpp
  src/layout_checks.cpp
  src/floorplan_check.cpp
  src/block_floorplan.cpp
  src/engine_activity.cpp
  src/approved_floorplan.cpp
  src/copper_density.cpp
  src/copper_rings.cpp
  src/copper_density_report.cpp
  src/net_bounds.cpp
  src/insulation_construction.cpp
  src/insulation.cpp
  src/insulation_3d_z.cpp
  src/board_measure.cpp
  src/insulation_surface.cpp
  src/isolation_slots.cpp
  src/copper_overlap.cpp
  src/audit_report.cpp
  src/verification_scorecard.cpp
  src/conflict_sat.cpp
  src/diagnose_opens.cpp
  src/detour_via_explain.cpp
  src/unrouted_explain.cpp
  src/unrouted_explain_pool.cpp
  src/region_infer.cpp
  src/decoupling_placement.cpp
  src/floorplan_signals.cpp
  src/layout_copper.cpp
  src/layout_match.cpp
  src/layout_template.cpp
  src/designator_placement.cpp
  src/silk_refdes_placer.cpp
  src/floorplan_svg.cpp
  src/ai_routability.cpp
  src/ai_routing_guidance.cpp
  src/thermal_placement.cpp
  src/place_route_loop.cpp
  src/obstacles.cpp
  src/router.cpp
  src/router_session_daemon.cpp
  src/router_grid.cpp
  src/estimate.cpp
  src/global_router.cpp
  src/rnd_tree.cpp
  src/page_alloc.cpp
  src/ccd_domains.cpp
  src/exact_copper_simd.cpp
  src/learned_potential.cpp
  src/router_search.cpp
  src/router_bounds.cpp
  src/router_surface.cpp
  src/router_negotiate.cpp
  src/router_endgame.cpp
  src/router_repair.cpp
  src/router_speculate.cpp
  src/conflict_replay.cpp
  src/ai_route_trace.cpp
  src/ai_repair_ranker.cpp
  src/router_wave.cpp
  src/wave_replay.cpp
  src/router_escape.cpp
  src/escape_lanes.cpp
  src/escape_site_density.cpp
  src/clear_path_recovery.cpp
  src/gpu_bga_escape.cpp
  src/router_cleanup.cpp
  src/router_incremental.cpp
  src/router_portfolio.cpp
  src/portfolio_pareto.cpp
  src/via_price_hull.cpp
  src/variant_portfolio.cpp
  src/ai_route_proposals.cpp
  src/ai_portfolio_selector.cpp
  src/gpu_mis.cpp
  src/ai_device_select.cpp
  src/local_ai_model_manager.cpp
  src/ai_native_runtime.cpp
  src/ai_kv_quant_planner.cpp
  src/ai_npu.cpp
  src/ai_flm_npu_provider.cpp
  src/ai_moe_offload_planner.cpp
  src/gpu_capability.cpp
  src/power_planes.cpp
  src/rf_copper.cpp
  src/coax_launch_synth.cpp
  src/pcb_antenna_synth.cpp
  src/rf_frontend_audit.cpp
  src/patch_array_synth.cpp
  src/nfc_coil_synth.cpp
  src/rf_primitive.cpp
  src/bga_power_reserve.cpp
  src/pour_island_bridge.cpp
  src/return_via_repair.cpp
  src/object_electrical_class.cpp
  src/layer_impedance_preview.cpp
  src/power_stage_pours.cpp
  src/routing_plan.cpp
  src/native_plan.cpp
  src/native_checkpoint.cpp
  src/native_pdf_datasheet.cpp
  src/pin_audit.cpp
  src/pex_extract.cpp
  src/stackup_dispersion.cpp
  src/stackup_profile_binder.cpp
  src/receiver_noise_inspect.cpp
  src/schematic_sweeps.cpp
  src/em3d_contract.cpp
  src/wire_antenna_mom.cpp
  src/em3d_radiation.cpp
  src/em3d_field_slices.cpp
  src/inductive_sensor_synth.cpp
  src/em3d_regime.cpp
  src/em3d_pad_cutout.cpp
  src/em3d_verify.cpp
  src/em3d_macromodel.cpp
  src/switching_stress.cpp
  src/spice_sim.cpp
  src/monte_carlo_yield.cpp
  src/mixed_signal_cosim.cpp
  src/support_circuit_audit.cpp
  src/external_spice_adapter.cpp
  src/spice_gpu.cpp
  src/sparse_lu.cpp
  src/sparse_sweep_diag.cpp
  src/sparse_solver_dispatch.cpp
  src/sparse_lu_accelerate.cpp
  src/ibis.cpp
  src/serdes_com.cpp
  src/teardrops.cpp
  src/bus_guidance.cpp
  src/pin_assignment.cpp
  src/fpga_pin_exchange.cpp
  src/bus_router.cpp
  src/swap_contract.cpp
  src/swap_change_record.cpp
  src/wide_bus_swizzle.cpp
  src/hw_fw_fpga_cosynth.cpp
  src/adc_quiet_scheduler.cpp
  src/swap_schematic_apply.cpp
  src/multi_unit_reannotate.cpp
  src/gate_loop.cpp
  src/existing.cpp
  src/manual_trace.cpp
  src/trace_drag.cpp
  src/pns_shove.cpp
  src/loop_removal.cpp
  src/trace_via_insert.cpp
  src/pair_part_drag.cpp
  src/verify.cpp
  src/smooth.cpp
  src/widen_kept.cpp
  src/route_quality.cpp
  src/route_tidy.cpp
  src/interactive_gloss.cpp
  src/topology_lock.cpp
  src/auto_part_move.cpp
  src/clearance_metrics.cpp
  src/track_targets.cpp
  src/ses_reader.cpp
  src/ses_writer.cpp
  src/ses_import_compat.cpp
  src/checkpoint.cpp
  src/live_view.cpp
  src/scene_2d.cpp
  src/scene_2d_js.cpp
  src/live_view_3d.cpp
  src/assembly_view_3d.cpp
  src/live_scene.cpp
  src/scene_export.cpp
  src/scene_worker.cpp
  src/studio_render.cpp
  src/studio_gpu_path_tracer.cpp
  src/gui_png.cpp
  src/scene_asset_cache.cpp
  src/project_resources.cpp
  src/step_mesh_solder.cpp
  src/doctor.cpp
  src/cli.cpp
  src/ci_card.cpp
  src/job_spec.cpp
  src/worker_protocol.cpp
  src/worker_server.cpp
  src/worker_client.cpp
  src/complete_route.cpp
  src/preflight.cpp
  src/rule_coverage.cpp
  src/rule_formula.cpp
  src/constraint_workbook.cpp
  src/kicad_rule_support.cpp
  src/zone_fill_check.cpp
  src/zone_signature.cpp
  src/zone_void_audit.cpp
  src/input_referee.cpp
  src/board_workflow_checks.cpp
  src/canvas_focus_notes.cpp
  src/dense_hit_picker.cpp
  src/gui_document.cpp
  src/gui_daily_ergonomics.cpp
  src/gui_history.cpp
  src/library_repair.cpp
  src/gui_inspector.cpp
  src/gui_interactive_router.cpp
  src/editor_extension_api.cpp
  src/coedit_coordinator.cpp
  src/collab_oplog.cpp
  src/workbench_activebom_dblib_collab.cpp
  src/gui_activebom_collab.cpp
  src/native_shell.cpp
  src/native_menus.cpp
  src/native_dialogs.cpp
  src/os_accessibility.cpp
  src/a11y_tree_nav.cpp
  src/gui_runner.cpp
  src/save_review_markers.cpp
  src/schematic_guided_place.cpp
  src/pad_align_snap.cpp
  src/copper_fault_overlay.cpp
  src/local_clearance.cpp
  src/net_stackup_preview.cpp
  src/multi_trace_gesture.cpp
  src/gui_pcb.cpp
  src/viewport_rotation.cpp
  src/gui_rule_lens.cpp
  src/board_search.cpp
  src/gui_schematic.cpp
  src/gui_schematic_editor.cpp
  src/gui_layer_grid.cpp
  src/adaptive_block_reuse.cpp
  src/ai_adaptive_tier_router.cpp
  src/ai_bench_multimodal_diag.cpp
  src/ai_bringup_test_gen.cpp
  src/ai_cost_cliff_optimizer.cpp
  src/ai_cost_cliff_native.cpp
  src/shop_tariff.cpp
  src/panel_designs.cpp
  src/strip_feed.cpp
  src/ai_datasheet_rag_bboxes.cpp
  src/ai_fastpath_prefix_delta.cpp
  src/ai_ghost_diff_preview.cpp
  src/prototype_rework.cpp
  src/ai_gpu_arbiter.cpp
  src/ai_hw_fw_copilot.cpp
  src/ai_hw_fw_project.cpp
  src/ai_npu_ort_qual.cpp
  src/ai_pareto_explorer.cpp
  src/ai_board_optimizer.cpp
  src/ai_progressive_verify.cpp
  src/ai_visual_lasso.cpp
  src/ai_vlm_datasheet_digitizer.cpp
  src/apple_silicon_cpu_squeeze.cpp
  src/cad_extension_platform.cpp
  src/cam_compare_aoi_audit.cpp
  src/cli_tui.cpp
  src/concurrent_project_reconciler.cpp
  src/copper_legalize.cpp
  src/cut_capacity.cpp
  src/preroute_pinout.cpp
  src/daily_edit_ergonomics.cpp
  src/diff_pair_stagger_crossover.cpp
  src/electrical_drc_pack.cpp
  src/em3d_cma.cpp
  src/em3d_electrothermal.cpp
  src/em3d_floquet_array.cpp
  src/em3d_optimetrics.cpp
  src/enclosure_gasket_mount_fem.cpp
  src/fdtd_materials.cpp
  src/gpu_scoped_metal.cpp
  src/gui_ai_abstention_quickfill.cpp
  src/gui_ai_ghost_carousel.cpp
  src/gui_ai_quiet_canvas.cpp
  src/gui_ai_trust_persistence.cpp
  src/gui_constraint_matrix.cpp
  src/gui_hazard_explorer.cpp
  src/hazard_explorer_cockpit.cpp
  src/hdi_via_structures.cpp
  src/hdi_via_templates.cpp
  src/ip_export_redactor.cpp
  src/export_redaction.cpp
  src/ipc4761_dfsc_altfit.cpp
  src/ipc4761_dfsc_audit.cpp
  src/keymap_presets.cpp
  src/large_board_scaling.cpp
  src/layer_direction_profile.cpp
  src/live_stall_replay.cpp
  src/metal4_timeline_bvh_refit_cpu.cpp
  src/metal_scoped_kernels_cpu.cpp
  src/moisture_hygro_fem.cpp
  src/multichannel_rooms.cpp
  src/multiphysics_materials.cpp
  src/open_repair_diagnosis.cpp
  src/package_micromech_fem.cpp
  src/padstack_library_editor.cpp
  src/hrpad_library.cpp
  src/gui_padstack_editor.cpp
  src/physics_eval_harness.cpp
  src/placer_vulkan.cpp
  src/process_profile_provenance.cpp
  src/search_efficiency_guards.cpp
  src/spice_execution_sandbox.cpp
  src/spice_wca_optimizer.cpp
  src/spice_wca_opt.cpp
  src/srj_io.cpp
  src/tsv_rc_extract.cpp
  src/undo_toast_lib_repair.cpp
  src/wave_longtail_accel.cpp
  src/worker_shm_transport.cpp
  src/z_axis_clearance.cpp
  src/zen5_avx512_accel.cpp
  src/zone_refiller.cpp
  src/incremental_copper_healer.cpp
  src/ai_bench_bringup_copilot.cpp
  src/ai_dru_rule_author.cpp
  src/ai_house_rules_brief.cpp
  src/ai_pack_lifecycle_guard.cpp
  src/ai_stream_speculative.cpp
  src/ai_subcircuit_synth.cpp
  src/ai_subcircuit_pdf.cpp
  src/ai_tool_orchestrator.cpp
  src/ai_trusted_framing_compact.cpp
  src/ai_voice_lab_companion.cpp
  src/aidt_bus_tuner.cpp
  src/amd_bvh_rayquery_vulkan.cpp
  src/amd_rdna_squeeze_vulkan.cpp
  src/bootstrap_zvs_audit.cpp
  src/bus_opto_capture_audit.cpp
  src/fault_event_trace_audit.cpp
  src/photoelectric_wlcsp_audit.cpp
  src/bvh_batch_filter.cpp
  src/cad_console_strokes.cpp
  src/canvas_3d_collision.cpp
  src/live_pcb_canvas.cpp
  src/capacitor_eol_aging.cpp
  src/capacitor_aging_audit.cpp
  src/cascaded_tdr_correlator.cpp
  src/tdr_inspector.cpp
  src/si_pi_canvas_overlay.cpp
  src/component_rules.cpp
  src/connector_esd_corridor.cpp
  src/context_properties_dock.cpp
  src/cset_xnet_templates.cpp
  src/cset_document.cpp
  src/cset_rules.cpp
  src/dense_shove_replay.cpp
  src/dfa_4way_matrix.cpp
  src/dynamic_copper_healer.cpp
  src/dynamic_phase_hud.cpp
  src/em3d_eigenmode.cpp
  src/em3d_flex_curved.cpp
  src/em3d_bent_flex.cpp
  src/em3d_layered_mesher.cpp
  src/em3d_waveport.cpp
  src/exact_raster_amd.cpp
  src/feedthrough_esl_audit.cpp
  src/field_dataset_pipeline.cpp
  src/field_dataset_sources.cpp
  src/gpu_bvh_solver_amd.cpp
  src/gpu_scoped_cuda_host.cpp
  src/gpu_scoped_intel_vulkan.cpp
  src/gpu_vendor_scoped_kernels.cpp
  src/gpu_wave_tables_hip.cpp
  src/gui_ai_design_review_board.cpp
  src/gui_ai_spatial_overlay.cpp
  src/gui_physics_play.cpp
  src/hip_exact_raster.cpp
  src/hip_explain_unrouted.cpp
  src/hip_wave_tables.cpp
  src/hs_channel_reach_cphy.cpp
  src/hs_reach_repeater_audit.cpp
  src/hw_auto_calibrator.cpp
  src/hyp_export.cpp
  src/inductor_stray_field_audit.cpp
  src/inductor_stray_nearfield.cpp
  src/interactive_loop_router.cpp
  src/item300_stickhub_placer_fix.cpp
  src/kicad11_schema_preserve.cpp
  src/land_pattern_audit.cpp
  src/layer_stack_advisor.cpp
  src/live_dfx_engine.cpp
  src/mains_mov_fault_coord.cpp
  src/mbe_reqif_library_gov.cpp
  src/multiboard_system_matcher.cpp
  src/multiphysics_spec_oplog.cpp
  src/placer_hip.cpp
  src/power_domain_backpower.cpp
  src/backpower_audit.cpp
  src/semantic_merge_driver.cpp
  src/circuit_crate.cpp
  src/power_tree_smt.cpp
  src/hrproof.cpp
  src/spatial_redundancy.cpp
  src/sleep_leakage.cpp
  src/power_layer_route_guard.cpp
  src/project_git_sidebar.cpp
  src/project_files.cpp
  src/regional_stack_si.cpp
  src/rf_feed_poc_audit.cpp
  src/poc_choke_ladder_audit.cpp
  src/scribble_trunk_router.cpp
  src/session_replay_gpu_backoff.cpp
  src/multidomain_pdn_gen7.cpp
  src/shunt_spreading_sense.cpp
  src/shunt_spreading_audit.cpp
  src/si_canvas_heatmaps.cpp
  src/ssc_cdr_replay.cpp
  src/studio_pcb_surface_baker.cpp
  src/studio_rt_pathtracer.cpp
  src/supply_chain_risk_msri.cpp
  src/surface_flux_leakage_2d.cpp
  src/guard_tia_seebeck_audit.cpp
  src/thermal_bci_rom_fmu_idf.cpp
  src/thermal_solder_specialty.cpp
  src/specialty_power_rf.cpp
  src/topological_cdt_router.cpp
  src/topological_sketch_router.cpp
  src/trace_style_neck_report.cpp
  src/unrouted_explain_gpu.cpp
  src/widebus_swizzle_opt.cpp
  src/ai_command_bar_actions.cpp
  src/ai_design_intent_contract.cpp
  src/ai_intent_watch.cpp
  src/ai_design_review_room.cpp
  src/build_replay_callouts.cpp
  src/native_build_replay.cpp
  src/design_time_machine.cpp
  src/visual_time_machine.cpp
  src/em3d_blackbox_comp.cpp
  src/em3d_field_calc.cpp
  src/em3d_sbr.cpp
  src/enclosure_process_dfm.cpp
  src/escape_recovery_engine.cpp
  src/gpu_wave_tables_metal.cpp
  src/magnetics_mqs_fem.cpp
  src/metal_explain_unrouted_cpu.cpp
  src/metal_wave_tables_cpu.cpp
  src/milestone_tutorial_engine.cpp
  src/gui_tutorial_engine.cpp
  src/negotiable_escape_corridors.cpp
  src/placement_closure.cpp
  src/placement_lower_bound.cpp
  src/placement_compare.cpp
  src/studio_component_pbr.cpp
  src/studio_post_stage.cpp
  src/studio_photo.cpp
  src/teardrops_parity.cpp
  src/thermal_transient_nl.cpp
  src/vibro_acoustic_piezo.cpp
  src/viewport_inspect_lock.cpp
  src/project_view_only.cpp
  src/gui_options.cpp
  src/gui_hud_presets.cpp
  src/gui_quick_view.cpp
  src/gui_thermal_overlay.cpp
  include/kr/gui_thermal_overlay.hpp
  src/gui_thermal_figure.cpp
  include/kr/gui_thermal_figure.hpp
  src/gui_xray_view.cpp
  include/kr/gui_xray_view.hpp
  src/gui_theme.cpp
  src/gui_theme_custom.cpp
  src/gui_telemetry_tokens.cpp
)
# Keep the HTML report usable offline. Reconfigure when a page changes.
file(GLOB symptom_pages CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/docs/troubleshooting/*.md")
list(SORT symptom_pages)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${symptom_pages})
set(symptom_rows "")
foreach(page IN LISTS symptom_pages)
  get_filename_component(symptom "${page}" NAME_WE)
  file(READ "${page}" advice)
  string(APPEND symptom_rows "{\"${symptom}\", R\"advice(${advice})advice\"},\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/kr/troubleshooting.inc" CONTENT "${symptom_rows}")

# The version (project() above) and Git commit reach the code through a generated header.
set(KR_BUILD_COMMIT "" CACHE STRING
    "Override the build commit in --version and JSON reports (empty: detect from Git, or unknown without Git)")
find_program(KR_GIT_EXECUTABLE git)
if(WIN32 AND KR_GIT_EXECUTABLE)
  # The Git for Windows launcher starts another process. The offline policy forbids that.
  execute_process(COMMAND "${KR_GIT_EXECUTABLE}" --exec-path
    OUTPUT_VARIABLE kr_git_bin OUTPUT_STRIP_TRAILING_WHITESPACE)
  file(TO_CMAKE_PATH "${kr_git_bin}" kr_git_bin)
  set_property(SOURCE src/project_git_sidebar.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS "KR_LOCAL_GIT_EXE=\"${kr_git_bin}/git.exe\"")
endif()
set(KR_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/kr/version.hpp")
set(KR_BUILD_COMMIT_ARGS
  "-DKR_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
  "-DKR_VERSION_IN=${CMAKE_CURRENT_SOURCE_DIR}/include/kr/version.hpp.in"
  "-DKR_VERSION_OUT=${KR_VERSION_HEADER}"
  "-DPROJECT_VERSION=${PROJECT_VERSION}"
  "-DKR_GIT_EXECUTABLE=${KR_GIT_EXECUTABLE}"
)
execute_process(
  COMMAND "${CMAKE_COMMAND}" ${KR_BUILD_COMMIT_ARGS}
          "-DKR_BUILD_COMMIT_OVERRIDE=${KR_BUILD_COMMIT}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_commit.cmake"
  RESULT_VARIABLE kr_version_rc
)
if(NOT kr_version_rc EQUAL 0)
  message(FATAL_ERROR "Failed to generate ${KR_VERSION_HEADER}")
endif()
add_custom_target(kr_version_header
  COMMAND "${CMAKE_COMMAND}" ${KR_BUILD_COMMIT_ARGS}
          "-DKR_BUILD_COMMIT_OVERRIDE=${KR_BUILD_COMMIT}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_commit.cmake"
  BYPRODUCTS "${KR_VERSION_HEADER}"
  COMMENT "Checking build commit"
  VERBATIM
)
add_dependencies(kr_core kr_version_header)
target_include_directories(kr_core PUBLIC include ${CMAKE_CURRENT_BINARY_DIR}/generated PRIVATE src)
find_package(Threads REQUIRED)
target_link_libraries(kr_core PUBLIC Threads::Threads PRIVATE ${CMAKE_DL_LIBS})
option(KR_LIVE_ZSTD "Use installed zstd for live replay frames" ON)
if(KR_LIVE_ZSTD)
  find_package(zstd 1.4 CONFIG QUIET)
  foreach(codec IN ITEMS zstd::libzstd_static zstd::libzstd zstd::libzstd_shared)
    if(TARGET ${codec})
      target_link_libraries(kr_core PRIVATE ${codec})
      target_compile_definitions(kr_core PUBLIC KR_HAS_ZSTD=1)
      break()
    endif()
  endforeach()
endif()

# The local adapters use installed libraries only. CSV needs neither library.
find_package(SQLite3 QUIET)
find_path(KR_GIT2_INCLUDE_DIR git2.h)
find_library(KR_GIT2_LIBRARY NAMES git2)
set(kr_dblib_source src/workbench_activebom_dblib_collab.cpp)
if(SQLite3_FOUND)
  set_property(SOURCE ${kr_dblib_source} APPEND PROPERTY COMPILE_DEFINITIONS KR_DBLIB_SQLITE)
  if(TARGET SQLite3::SQLite3)
    target_link_libraries(kr_core PRIVATE SQLite3::SQLite3)
  else()
    target_link_libraries(kr_core PRIVATE SQLite::SQLite3)
  endif()
endif()
if(KR_GIT2_INCLUDE_DIR AND KR_GIT2_LIBRARY)
  set_property(SOURCE ${kr_dblib_source} APPEND PROPERTY COMPILE_DEFINITIONS KR_DBLIB_GIT)
  set_property(SOURCE ${kr_dblib_source} APPEND PROPERTY INCLUDE_DIRECTORIES "${KR_GIT2_INCLUDE_DIR}")
  target_link_libraries(kr_core PRIVATE "${KR_GIT2_LIBRARY}")
  if(APPLE)
    target_link_libraries(kr_core PRIVATE iconv)
  endif()
endif()

# Read a complete SQLite image in memory. Some builds omit this API.
find_package(SQLite3 3.31 QUIET)
if(SQLite3_FOUND)
  include(CheckCXXSymbolExists)
  include(CMakePushCheckState)
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_LIBRARIES SQLite::SQLite3)
  check_cxx_symbol_exists(sqlite3_deserialize "sqlite3.h" KR_SQLITE_DESERIALIZE)
  cmake_pop_check_state()
  if(KR_SQLITE_DESERIALIZE)
    target_compile_definitions(kr_core PRIVATE KR_MSRI_SQLITE=1)
    target_link_libraries(kr_core PRIVATE SQLite::SQLite3)
  endif()
endif()

if(APPLE)
  enable_language(OBJCXX)
  # Embed the same offline kernel that the CPU and Vulkan compile.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/studio_rt_pathtracer.cpp)
  file(READ src/studio_rt_pathtracer.cpp STUDIO_KERNEL)
  file(CONFIGURE OUTPUT generated/studio_kernel.inc CONTENT [=[R"STUDIO(
@STUDIO_KERNEL@
)STUDIO"]=] @ONLY)
  set_target_properties(kr_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  target_sources(kr_core PRIVATE
    src/studio_gpu_path_tracer_metal.mm
    src/gpu_scoped_metal_impl.mm
    src/metal4_timeline_bvh_refit.mm
    src/metal_explain_unrouted.mm
    src/metal_wave_tables.mm
    src/studio_rt_metal.mm
    src/gpu_bvh_solver_metal.mm
    src/gpu_wave_tables_metal_impl.mm
  )
  set_source_files_properties(
    src/studio_gpu_path_tracer_metal.mm
    src/gpu_scoped_metal_impl.mm
    src/metal4_timeline_bvh_refit.mm
    src/metal_explain_unrouted.mm
    src/metal_wave_tables.mm
    src/studio_rt_metal.mm
    src/gpu_bvh_solver_metal.mm
    src/gpu_wave_tables_metal_impl.mm
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_source_files_properties(
    src/gpu_wave_tables_metal.cpp
    src/gpu_bvh_solver_metal.mm
    src/gpu_wave_tables_metal_impl.mm
    PROPERTIES COMPILE_DEFINITIONS KR_METAL_TABLES=1)
  target_link_libraries(kr_core PRIVATE "-framework Accelerate" "-framework Metal" "-framework Foundation")
else()
  target_sources(kr_core PRIVATE src/gpu_bvh_solver_metal.mm)
  set_source_files_properties(src/gpu_bvh_solver_metal.mm PROPERTIES LANGUAGE CXX)
endif()

option(KR_ENABLE_METAL "Build the opt-in exact raster experiment on Apple GPUs (item 212)" OFF)
target_sources(kr_core PRIVATE src/exact_raster.cpp)
if(APPLE AND KR_ENABLE_METAL)
  enable_language(OBJCXX)
  set_target_properties(kr_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  target_sources(kr_core PRIVATE experiments/native_gpu/raster_metal.mm src/metal_scoped_kernels.mm)
  set_source_files_properties(experiments/native_gpu/raster_metal.mm src/metal_scoped_kernels.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_source_files_properties(src/exact_raster.cpp src/metal_scoped_kernels_cpu.cpp PROPERTIES COMPILE_DEFINITIONS KR_ENABLE_METAL=1)
  target_link_libraries(kr_core PRIVATE "-framework Metal" "-framework Foundation")
endif()

option(KR_STEP_HEIGHTS "Read part heights from STEP files with Open CASCADE" OFF)
if(KR_STEP_HEIGHTS)
  find_package(OpenCASCADE REQUIRED)
  target_sources(kr_core PRIVATE src/step_height.cpp)
  target_include_directories(kr_core SYSTEM PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_compile_definitions(kr_core PRIVATE KR_STEP_HEIGHTS)
  target_link_libraries(kr_core PRIVATE TKSTEP TKXSBase TKBRep TKMath TKernel TKTopAlgo)
endif()

option(KR_FDTD_METAL "Build the experimental Metal field kernel on macOS" OFF)
if(KR_FDTD_METAL)
  if(NOT APPLE)
    message(FATAL_ERROR "KR_FDTD_METAL requires an Apple SDK")
  endif()
  enable_language(OBJCXX)
  set(yee_metal "${CMAKE_CURRENT_SOURCE_DIR}/experiments/native_gpu/fdtd_yee.metal")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${yee_metal}")
  file(READ "${yee_metal}" yee_source)
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/fdtd_yee_metal.inc"
       CONTENT [=[R"metal(@yee_source@)metal"]=] @ONLY)
  target_sources(kr_core PRIVATE src/fdtd_metal.mm src/fdtd_materials_metal.mm "${yee_metal}")
  set_source_files_properties("${yee_metal}" PROPERTIES HEADER_FILE_ONLY TRUE)
  set_source_files_properties(src/fdtd_metal.mm src/fdtd_materials_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_target_properties(kr_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  set_source_files_properties(src/fdtd_accel.cpp src/fdtd_metal.mm src/fdtd_materials.cpp src/fdtd_materials_metal.mm PROPERTIES COMPILE_DEFINITIONS KR_FDTD_METAL=1)
  target_link_libraries(kr_core PRIVATE "-framework Metal" "-framework Foundation")
endif()

option(KR_FDTD_VULKAN "Build the experimental binary64 Vulkan field kernel" OFF)
if(KR_FDTD_VULKAN)
  find_package(Vulkan REQUIRED)
  find_program(KR_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  find_program(KR_SPIRV_VAL spirv-val HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  set(yee_shader "${CMAKE_CURRENT_SOURCE_DIR}/experiments/native_gpu/fdtd_yee.comp")
  set(yee_output "${CMAKE_CURRENT_BINARY_DIR}/generated/fdtd_yee.inc")
  add_custom_command(OUTPUT "${yee_output}"
    COMMAND "${KR_GLSLC}" --target-env=vulkan1.1 "${yee_shader}" -o fdtd_yee.spv
    COMMAND "${KR_SPIRV_VAL}" --target-env vulkan1.1 fdtd_yee.spv
    COMMAND "${KR_GLSLC}" --target-env=vulkan1.1 -mfmt=num "${yee_shader}" -o "${yee_output}"
    DEPENDS "${yee_shader}" VERBATIM)
  target_sources(kr_core PRIVATE "${yee_output}")
  target_compile_definitions(kr_core PRIVATE KR_FDTD_VULKAN=1)
  target_link_libraries(kr_core PRIVATE Vulkan::Vulkan)
endif()
set(KR_TEST_HASH_SALT "" CACHE STRING "Test only: perturb router hash tables (1 or 2)")
if(NOT KR_TEST_HASH_SALT STREQUAL "")
  if(NOT KR_TEST_HASH_SALT MATCHES "^[12]$")
    message(FATAL_ERROR "KR_TEST_HASH_SALT must be 1 or 2")
  endif()
  target_compile_definitions(kr_core PUBLIC KR_TEST_HASH_SALT=${KR_TEST_HASH_SALT})
endif()
if(WIN32)
  target_link_libraries(kr_core PRIVATE ws2_32 shell32 advapi32 userenv setupapi cfgmgr32 wintrust crypt32 winhttp)
endif()

# Step MC6(a) (plan item 78): compile x86-64 AVX2 and AVX-512 exact-copper kernels in isolated
# translation units so runtime CPUID + OS XGETBV dispatch works portably across Clang, GCC, and
# MSVC without emitting illegal instructions into generic code or breaking ARM64 builds.
set(KR_ARCH_X86_64 FALSE)
if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$")
  set(KR_ARCH_X86_64 TRUE)
endif()
if(APPLE AND CMAKE_OSX_ARCHITECTURES AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "x86_64")
  set(KR_ARCH_X86_64 FALSE)
endif()
if(KR_APPLE_CPU_TRIAL)
  # All users of the worker types must use the same layout.
  target_compile_definitions(kr_core PUBLIC KR_APPLE_CPU_TRIAL=1)
endif()
if(KR_EXACT_SIMD_NEON)
  target_sources(kr_core PRIVATE src/exact_copper_simd_neon.cpp)
  set_source_files_properties(src/exact_copper_simd.cpp src/exact_raster.cpp PROPERTIES COMPILE_DEFINITIONS KR_EXACT_SIMD_NEON=1)
endif()
if(KR_ARCH_X86_64)
  target_sources(kr_core PRIVATE
    src/exact_copper_simd_avx2.cpp
    src/exact_copper_simd_avx512.cpp
  )
  target_compile_definitions(kr_core PRIVATE KR_EXACT_SIMD_X86_64=1)
  if(MSVC)
    set_source_files_properties(src/exact_copper_simd_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    set_source_files_properties(src/exact_copper_simd_avx512.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
  else()
    set_source_files_properties(src/exact_copper_simd_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2")
    set_source_files_properties(src/exact_copper_simd_avx512.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mavx512f;-mavx512dq;-mavx512vl")
  endif()
endif()

if(MSVC)
  target_compile_options(kr_core PRIVATE /W4 /permissive- /utf-8 /bigobj)
  target_compile_definitions(kr_core PRIVATE _CRT_SECURE_NO_WARNINGS)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # clang-cl sets MSVC=TRUE and skips the else() branch below; with /arch:AVX2 or higher it
    # defaults to -ffp-contract=on, which enables FMA contraction and changes rounding. Routing
    # must be identical across compilers and instruction sets.
    target_compile_options(kr_core PUBLIC /clang:-ffp-contract=off)
  endif()
  if(KR_WERROR)
    target_compile_options(kr_core PRIVATE /WX)
  endif()
else()
  target_compile_options(kr_core PRIVATE -Wall -Wextra -Wpedantic)
  # No fused multiply-add contraction: ARM compilers contract by default, which changes
  # rounding and so the routes. Routing must be identical on every platform. PUBLIC, because the
  # headers hold inline arithmetic (dot, cross, norm) that every target using them compiles too.
  target_compile_options(kr_core PUBLIC -ffp-contract=off)
  if(KR_WERROR)
    target_compile_options(kr_core PRIVATE -Werror)
  endif()
endif()

function(kr_coverage target)
  if(KR_COVERAGE AND NOT MSVC)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # Source-based coverage at -O1: keeps the A* test suite fast with accurate line mapping and
      # per-process .profraw output (no shared .gcda lock contention).
      target_compile_options(${target} PUBLIC -fprofile-instr-generate -fcoverage-mapping -O1 -g)
      target_link_options(${target} PUBLIC -fprofile-instr-generate)
    else()
      # Atomic counters: the router is multithreaded, and racy counters give gcovr negative hits.
      target_compile_options(${target} PUBLIC --coverage -O0 -g -fprofile-update=atomic)
      target_link_options(${target} PUBLIC --coverage)
    endif()
  endif()
endfunction()
kr_coverage(kr_core)

if(KR_ENABLE_GPU_MIS_HIP OR KR_GPU_ESCAPE_MACROS OR KR_GPU2_SCREEN)
  include(cmake/HyperRouteHip.cmake)
endif()
if(KR_ENABLE_GPU_MIS_HIP)
  kr_hip_object(kr_gpu_mis_hip_obj src/gpu_mis_hip.hip src/gpu_mis_hip.hpp include/kr/gpu_mis.hpp include/kr/router.hpp)
  target_sources(kr_core PRIVATE "${kr_gpu_mis_hip_obj}")
  set_property(SOURCE src/gpu_mis.cpp APPEND PROPERTY COMPILE_DEFINITIONS KR_ENABLE_GPU_MIS_HIP=1)
  target_link_libraries(kr_core PRIVATE "${kr_hip_runtime}")
endif()

option(KR_GPU_PLACER "Build the Vulkan grid placer (item 217)" OFF)
option(KR_METAL_PLACER "Build the Apple Metal grid placer (item 217)" OFF)
if(KR_METAL_PLACER)
  if(NOT APPLE OR KR_GPU_PLACER)
    message(FATAL_ERROR "KR_METAL_PLACER requires Apple and KR_GPU_PLACER=OFF.")
  endif()
  enable_language(OBJCXX)
  target_sources(kr_core PRIVATE experiments/native_gpu/placer_metal.mm)
  target_compile_definitions(kr_core PRIVATE KR_METAL_PLACER)
  set_source_files_properties(experiments/native_gpu/placer_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_target_properties(kr_core PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  target_link_libraries(kr_core PRIVATE "-framework Metal" "-framework Foundation")
elseif(KR_GPU_PLACER)
  find_path(KR_VULKAN_HEADERS vulkan/vulkan_raii.hpp HINTS "$ENV{VULKAN_SDK}/Include" "$ENV{VULKAN_SDK}/include" REQUIRED)
  find_program(KR_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  set(placer_shader "${CMAKE_CURRENT_SOURCE_DIR}/experiments/native_gpu/placer_density.comp")
  set(placer_code "${CMAKE_CURRENT_BINARY_DIR}/generated/placer_density.inc")
  add_custom_command(OUTPUT "${placer_code}"
    COMMAND "${KR_GLSLC}" --target-env=vulkan1.0 -mfmt=c "${placer_shader}" -o "${placer_code}"
    DEPENDS "${placer_shader}" VERBATIM)
  target_sources(kr_core PRIVATE "${placer_code}")
  target_compile_definitions(kr_core PRIVATE KR_GPU_PLACER)
  target_include_directories(kr_core SYSTEM PRIVATE "${KR_VULKAN_HEADERS}")
  target_link_libraries(kr_core PRIVATE ${CMAKE_DL_LIBS})
endif()

option(KR_SPICE_ACCELERATE "Compare sparse circuit LU with Apple Accelerate on macOS" OFF)
if(KR_SPICE_ACCELERATE)
  if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    find_library(KR_ACCELERATE_FRAMEWORK Accelerate)
  endif()
  if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND KR_ACCELERATE_FRAMEWORK)
    target_compile_definitions(kr_core PRIVATE KR_SPICE_ACCELERATE=1)
    target_link_libraries(kr_core PRIVATE ${KR_ACCELERATE_FRAMEWORK})
  else()
    message(STATUS "Accelerate sparse LU unavailable. Use the portable solver.")
  endif()
endif()

option(KR_ADVICE_VULKAN "Build the offline Vulkan circuit advice helper" OFF)
option(KR_ADVICE_CUDA "Build the offline CUDA circuit advice helper" OFF)
if(KR_ADVICE_VULKAN OR KR_ADVICE_CUDA)
  add_subdirectory(experiments/native_gpu/advice)
endif()

option(KR_SPICE_VULKAN "Build the experimental FP64 Vulkan PEX transient solver" OFF)
option(KR_SPICE_CUDSS "Use a locally installed NVIDIA CUDA cuDSS sparse solver for PEX" OFF)
if(KR_SPICE_VULKAN OR KR_SPICE_CUDSS)
  include(experiments/native_gpu/spice.cmake)
endif()

option(KR_PERSISTENT_RT "Build experimental Vulkan ray index for static track clearance" OFF)
if(KR_PERSISTENT_RT)
  find_package(Vulkan REQUIRED)
  find_program(KR_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  set(rt_dir "${CMAKE_CURRENT_SOURCE_DIR}/bench/gridless_rt")
  add_library(kr_ray_backend STATIC "${rt_dir}/gpu.cpp")
  target_compile_features(kr_ray_backend PRIVATE cxx_std_20)
  target_link_libraries(kr_ray_backend PRIVATE Vulkan::Vulkan)
  target_sources(kr_core PRIVATE "${rt_dir}/live.cpp")
  target_compile_definitions(kr_core PUBLIC KR_PERSISTENT_RT)
  target_link_libraries(kr_core PRIVATE kr_ray_backend)
  add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/persistent.spv"
    COMMAND "${KR_GLSLC}" --target-env=vulkan1.2 -O "${rt_dir}/persistent.comp" -o "${CMAKE_CURRENT_BINARY_DIR}/persistent.spv"
    DEPENDS "${rt_dir}/persistent.comp" VERBATIM)
  add_custom_target(kr_ray_shader DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/persistent.spv")
  add_dependencies(kr_core kr_ray_shader)
endif()

# CMake does not copy the IPO property from a library to its consumers.
function(kr_link_core target)
  target_link_libraries(${target} PRIVATE kr_core ${ARGN})
  if(KR_LTO OR NOT KR_PGO STREQUAL "OFF")
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
  endif()
endfunction()

# Only the transport and digest are shared with the router. The offline worker
# has no CLI job executor, editor, service or accelerator dependency.
add_library(kr_worker_io STATIC src/worker_frame.cpp src/input_sha256.cpp src/portable_from_chars.cpp)
target_link_libraries(kr_worker_io PUBLIC Threads::Threads)
target_include_directories(kr_worker_io PUBLIC include)
target_link_libraries(kr_core PUBLIC kr_worker_io)

add_executable(hyperroute-msri src/supply_chain_risk_msri_main.cpp)
kr_link_core(hyperroute-msri)

# Isolated LAN concurrent co-design transport (items 887, 894): keeps OpenSSL out of hyperroute's link line.
set(KR_HAS_CONCURRENT_LAN OFF)
if(WIN32)
  set(KR_HAS_CONCURRENT_LAN ON)
else()
  find_package(OpenSSL 1.1.1 QUIET COMPONENTS Crypto)
  if(OpenSSL_FOUND)
    set(KR_HAS_CONCURRENT_LAN ON)
  endif()
endif()
if(KR_HAS_CONCURRENT_LAN)
  add_library(kr_concurrent_lan STATIC src/concurrent_lan_session.cpp src/lan_corouting.cpp src/lan_unified_codesign.cpp)
  target_link_libraries(kr_concurrent_lan PUBLIC kr_core)
  if(WIN32)
    target_link_libraries(kr_concurrent_lan PRIVATE ws2_32 bcrypt)
  else()
    target_link_libraries(kr_concurrent_lan PRIVATE OpenSSL::Crypto)
    target_compile_definitions(kr_concurrent_lan PRIVATE KR_HAS_OPENSSL=1)
  endif()
  if(MSVC)
    target_compile_options(kr_concurrent_lan PRIVATE /W4 /permissive- /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
    target_compile_definitions(kr_concurrent_lan PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(kr_concurrent_lan PRIVATE -Wall -Wextra -Wpedantic $<$<BOOL:${KR_WERROR}>:-Werror>)
  endif()
  kr_coverage(kr_concurrent_lan)
endif()

# Keep the signature verifier out of the router and the isolated worker.
if(WIN32)
  set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()
if(KR_BUILD_GUI)
  find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS Crypto)
else()
  find_package(OpenSSL 1.1.1 QUIET COMPONENTS Crypto)
endif()
add_library(kr_autopilot OBJECT src/ai_autopilot_setup.cpp)
target_include_directories(kr_autopilot PRIVATE include)
if(NOT MSVC)
  target_compile_options(kr_autopilot PRIVATE -ffp-contract=off)
endif()
if(OpenSSL_FOUND)
  target_compile_definitions(kr_autopilot PRIVATE KR_AI_OPENSSL)
  target_link_libraries(kr_autopilot PRIVATE OpenSSL::Crypto)
endif()
kr_coverage(kr_autopilot)

add_library(kr_hr_assets STATIC src/hr_asset_format.cpp)
target_link_libraries(kr_hr_assets PUBLIC kr_core)
kr_coverage(kr_hr_assets)
add_executable(hyperroute-asset tools/hr_asset_cli.cpp)
target_link_libraries(hyperroute-asset PRIVATE kr_hr_assets)
if(MINGW)
  target_link_options(hyperroute-asset PRIVATE -municode)
endif()
kr_coverage(hyperroute-asset)
add_library(kr_ai_native STATIC src/ai_native_worker_protocol.cpp)
target_link_libraries(kr_ai_native PUBLIC kr_worker_io)
# Use the same rounding rules for stream metrics and the worker.
if(NOT MSVC)
  target_compile_options(kr_ai_native PRIVATE -ffp-contract=off)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(kr_ai_native PRIVATE /clang:-ffp-contract=off)
endif()
add_executable(hyperroute-ai-worker
  src/ai_native_worker_main.cpp
  src/ai_engineering_rpc.cpp
  src/ai_kv_offload_manager.cpp
  src/ai_kv_quant_planner.cpp
  src/ai_moe_offload_planner.cpp)
target_link_libraries(hyperroute-ai-worker PRIVATE kr_ai_native kr_core)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND OpenSSL_FOUND)
  target_link_libraries(hyperroute-ai-worker PRIVATE OpenSSL::Crypto)
  target_compile_definitions(hyperroute-ai-worker PRIVATE KR_SLOT_OPENSSL)
endif()
if(WIN32)
  target_compile_definitions(kr_ai_native PRIVATE _WIN32_WINNT=0x0A00)
  target_compile_definitions(hyperroute-ai-worker PRIVATE _WIN32_WINNT=0x0A00)
  target_link_libraries(kr_ai_native PRIVATE userenv advapi32 ole32)
  target_link_libraries(hyperroute-ai-worker PRIVATE advapi32 bcrypt)
endif()
include(cmake/HyperRouteAiRuntime.cmake)
kr_ai_runtime(hyperroute-ai-worker)

add_library(kr_ai STATIC src/ai_worker_protocol.cpp src/ai_worker_client.cpp src/ai_kv_offload_manager.cpp)
target_link_libraries(kr_ai PUBLIC kr_worker_io)
if(WIN32)
  target_link_libraries(kr_ai PRIVATE userenv advapi32)
  target_compile_definitions(kr_ai PRIVATE _WIN32_WINNT=0x0A00)
endif()
add_executable(hyperroute-ai src/ai_worker_main.cpp)
target_link_libraries(hyperroute-ai PRIVATE kr_ai)
target_include_directories(hyperroute-ai PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_library(kr_ai_python MODULE src/ai_worker_python.cpp)
target_link_libraries(kr_ai_python PRIVATE kr_ai)
set_target_properties(kr_ai kr_worker_io PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Keep the generated benchmark circuits out of the shipping router.
add_library(kr_spice_regimes STATIC src/spice_regime_bench.cpp)
target_include_directories(kr_spice_regimes PRIVATE src tests)
target_link_libraries(kr_spice_regimes PUBLIC kr_core)
add_executable(spice_regime_bench src/spice_regime_main.cpp)
target_link_libraries(spice_regime_bench PRIVATE kr_spice_regimes)

# Offline deck and response translation. No external solver dependency.
add_executable(kr_wire_antenna src/wire_antenna_mom.cpp)
target_compile_definitions(kr_wire_antenna PRIVATE KR_WIRE_ANTENNA_TOOL)
kr_link_core(kr_wire_antenna)

add_executable(kr_easyeda_to_kicad src/easyeda_project_converter.cpp)
target_compile_definitions(kr_easyeda_to_kicad PRIVATE KR_EASYEDA_PROJECT_MAIN)
kr_link_core(kr_easyeda_to_kicad)

foreach(target kr_autopilot kr_wire_antenna kr_easyeda_to_kicad kr_worker_io kr_ai_native hyperroute-ai-worker kr_ai hyperroute-ai kr_ai_python kr_spice_regimes spice_regime_bench kr_hr_assets hyperroute-asset)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic $<$<BOOL:${KR_WERROR}>:-Werror>)
  endif()
endforeach()
kr_coverage(kr_worker_io)

add_executable(kr_hrjob tools/hrjob.cpp)
kr_link_core(kr_hrjob)
if(KR_WERROR)
  if(MSVC)
    target_compile_options(kr_hrjob PRIVATE /W4 /WX)
  else()
    target_compile_options(kr_hrjob PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endif()

add_executable(kr_fab_drawings tools/fab_drawings.cpp)
kr_link_core(kr_fab_drawings)
if(KR_WERROR)
  if(MSVC)
    target_compile_options(kr_fab_drawings PRIVATE /W4 /WX)
  else()
    target_compile_options(kr_fab_drawings PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endif()
add_executable(kr_drc_refill_repair src/drc_refill_repair_main.cpp)
kr_link_core(kr_drc_refill_repair)

add_executable(kr_backdrill src/backdrill_main.cpp)
kr_link_core(kr_backdrill)
if(MSVC)
  target_compile_options(kr_backdrill PRIVATE /W4 /permissive- /utf-8)
  if(KR_WERROR)
    target_compile_options(kr_backdrill PRIVATE /WX)
  endif()
endif()

add_executable(kr_harness_cut_list src/harness_cut_list_main.cpp)
kr_link_core(kr_harness_cut_list)
if(MSVC)
  target_compile_options(kr_harness_cut_list PRIVATE /W4 /permissive- /utf-8)
  if(KR_WERROR)
    target_compile_options(kr_harness_cut_list PRIVATE /WX)
  endif()
endif()

add_executable(kr_block_check tools/block_check.cpp)
kr_link_core(kr_block_check)
add_executable(kr_pin_table tools/pin_table.cpp)
kr_link_core(kr_pin_table)
if(MSVC)
  target_compile_options(kr_pin_table PRIVATE /W4 /permissive- /utf-8)
  if(KR_WERROR)
    target_compile_options(kr_pin_table PRIVATE /WX)
  endif()
endif()

add_executable(kr_studio_patch src/studio_patch.cpp)
kr_link_core(kr_studio_patch)
if(MSVC)
  target_compile_options(kr_studio_patch PRIVATE /W4 /permissive- /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
else()
  target_compile_options(kr_studio_patch PRIVATE -Wall -Wextra -Wpedantic $<$<BOOL:${KR_WERROR}>:-Werror>)
endif()

add_executable(kr_local_board_check src/local_board_check.cpp)
kr_link_core(kr_local_board_check)
if(MSVC)
  target_compile_options(kr_local_board_check PRIVATE /W4 $<$<BOOL:${KR_WERROR}>:/WX>)
endif()

add_executable(kr_multiboard src/multiboard_main.cpp)
kr_link_core(kr_multiboard)
add_executable(hrproof-verify src/hrproof_verify_main.cpp)
if(MSVC)
  target_compile_options(hrproof-verify PRIVATE /W4 /permissive- /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
else()
  target_compile_options(hrproof-verify PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off $<$<BOOL:${KR_WERROR}>:-Werror>)
endif()
kr_coverage(hrproof-verify)

add_executable(hyperroute src/main.cpp)
kr_link_core(hyperroute)

if(KR_BUILD_PYTHON)
  find_package(Python3 REQUIRED COMPONENTS Interpreter Development.Module)
  set(PYBIND11_FINDPYTHON ON)
  find_package(pybind11 CONFIG REQUIRED)
  set_target_properties(kr_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
  pybind11_add_module(kr_python MODULE NO_EXTRAS bindings/hyperroute_module.cpp)
  set_target_properties(kr_python PROPERTIES OUTPUT_NAME hyperroute)
  target_include_directories(kr_python PRIVATE src)
  kr_link_core(kr_python)
  if(MSVC)
    target_compile_options(kr_python PRIVATE /bigobj /W4 $<$<BOOL:${KR_WERROR}>:/WX>)
  else()
    target_compile_options(kr_python PRIVATE -Wall -Wextra -Wpedantic $<$<BOOL:${KR_WERROR}>:-Werror>)
  endif()
endif()

# Item 257 is a separate study. Build only on request.
add_executable(kr_pin_permutation EXCLUDE_FROM_ALL tools/pin_permutation.cpp)
kr_link_core(kr_pin_permutation)

# Item 262 uses one synthetic array, outside the router.
add_executable(kr_joint_pin_escape EXCLUDE_FROM_ALL tools/joint_pin_escape.cpp)
kr_link_core(kr_joint_pin_escape)

if(KR_BUILD_GUI)
  set(KR_IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
  set(KR_IMGUI_SOURCES
    "${KR_IMGUI_DIR}/imgui.cpp"
    "${KR_IMGUI_DIR}/imgui_draw.cpp"
    "${KR_IMGUI_DIR}/imgui_tables.cpp"
    "${KR_IMGUI_DIR}/imgui_widgets.cpp"
    "${KR_IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp"
  )
  if(WIN32)
    list(APPEND KR_IMGUI_SOURCES
      "${KR_IMGUI_DIR}/backends/imgui_impl_win32.cpp"
      "${KR_IMGUI_DIR}/backends/imgui_impl_dx11.cpp"
    )
  else()
    find_package(glfw3 REQUIRED)
    find_package(OpenGL REQUIRED)
    list(APPEND KR_IMGUI_SOURCES
      "${KR_IMGUI_DIR}/backends/imgui_impl_glfw.cpp"
      "${KR_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp"
    )
  endif()
  add_library(kr_imgui STATIC ${KR_IMGUI_SOURCES})
  target_include_directories(kr_imgui SYSTEM PUBLIC "${KR_IMGUI_DIR}" "${KR_IMGUI_DIR}/backends")
  target_compile_features(kr_imgui PUBLIC cxx_std_20)
  if(MSVC)
    target_compile_options(kr_imgui PRIVATE /W0 /utf-8)
    target_compile_definitions(kr_imgui PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(kr_imgui PRIVATE -w)
  endif()
  if(NOT WIN32)
    target_link_libraries(kr_imgui PUBLIC glfw OpenGL::GL)
  endif()

  add_executable(hyperroute-gui
    src/gui_main.cpp
    src/gui_app.cpp
    src/gui_keymap.cpp
    src/gui_desktop.cpp
    src/gui_thermal_figure_panel.cpp
    src/gui_history_panel.cpp
    src/gui_hazard_explorer_panel.cpp
    src/gui_padstack_panel.cpp
    src/gui_daily_ergonomics_panel.cpp
    src/gui_ghost_review.cpp
    src/gui_matrix_panel.cpp
    src/gui_command_bar.cpp
    src/gui_local_ai_panel.cpp
    src/gui_order_check_panel.cpp
    src/gui_activebom_collab_panel.cpp
    src/gui_output_job_panel.cpp
    src/gui_project_files_panel.cpp
    src/gui_visual_time_machine.cpp
    src/gui_multiboard_systems_page.cpp
    src/gui_onboarding_wizard.cpp
    src/gui_enclosure_studio.cpp
    src/gui_studio.cpp
    src/gui_fast_placement_panel.cpp
    src/gui_schematic_subsheet_nav.cpp
    src/gui_board_search.cpp
    src/gui_board_search.hpp
    src/gui_schematic_view.cpp
    src/gui_icon.cpp
    src/gui_layer_grid_canvas.cpp
    src/gui_quick_canvas.cpp
    src/gui_xray_canvas.cpp
    src/gui_xray_canvas.hpp
    src/gui_dialogs.cpp
  )
  if(KR_HAS_CONCURRENT_LAN)
    target_link_libraries(hyperroute-gui PRIVATE kr_concurrent_lan)
    target_compile_definitions(hyperroute-gui PRIVATE KR_HAS_CONCURRENT_LAN=1)
  endif()
  kr_link_core(hyperroute-gui kr_imgui)
  add_dependencies(hyperroute-gui kr_hrjob)
  set(KR_AI_WORKER_PATH "" CACHE FILEPATH "Override the sibling offline AI worker")
  if(KR_AI_WORKER_PATH)
    target_compile_definitions(hyperroute-gui PRIVATE KR_AI_WORKER_PATH="${KR_AI_WORKER_PATH}")
  endif()
  set(KR_AI_TRUSTED_KEY "" CACHE FILEPATH "Trusted Ed25519 PEM public key (key_id.pub)")
  find_program(KR_GUI_KICAD_CLI NAMES kicad-cli)
  find_package(CURL QUIET)
  function(kr_gui_local_ai target)
    if(APPLE)
      target_link_libraries(${target} PRIVATE "-framework CoreGraphics")
    endif()
    if(CURL_FOUND)
      target_link_libraries(${target} PRIVATE CURL::libcurl)
      set_property(SOURCE src/gui_local_ai_panel.cpp TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS KR_AI_CURL)
    endif()
    if(KR_GUI_KICAD_CLI)
      set_property(SOURCE src/gui_ai_engineering.cpp TARGET_DIRECTORY ${target} APPEND PROPERTY
        COMPILE_DEFINITIONS KR_GUI_KICAD_CLI="${KR_GUI_KICAD_CLI}")
    endif()
    target_sources(${target} PRIVATE src/gui_ai_worker.cpp src/gui_ai_engineering.cpp src/gui_visual_lasso.cpp src/gui_bench_diag.cpp)
    target_link_libraries(${target} PRIVATE kr_ai_native kr_autopilot)
    target_link_libraries(${target} PRIVATE kr_ai)
    add_dependencies(${target} hyperroute-ai-worker)
    target_sources(${target} PRIVATE src/ai_digitizer_pdf.cpp src/gui_datasheet_digitizer.cpp)
    target_link_libraries(${target} PRIVATE OpenSSL::Crypto)
    target_compile_definitions(${target} PRIVATE KR_AI_OPENSSL)
    if(KR_AI_TRUSTED_KEY)
      target_compile_definitions(${target} PRIVATE KR_AI_TRUSTED_KEY="${KR_AI_TRUSTED_KEY}")
    endif()
  endfunction()
  # Stage the offline setup resources beside the GUI. No source path is baked into the binary.
  file(GLOB setup_plugin CONFIGURE_DEPENDS
       kicad_plugin/hyperroute_ipc/*.py kicad_plugin/hyperroute_ipc/*.png
       kicad_plugin/hyperroute_ipc/plugin.json kicad_plugin/hyperroute_ipc/requirements.txt)
  foreach(script IN ITEMS board_fact_verify cable_check compare_routes connectivity_diff connectivity_score
      design_query_mcp drc_physical_compare fab_outline fab_output_check gerber_freshness hrjob_assembly_3d
      hyperroute_mcp_server interface_diff
      kicad_noswig kicad_roundtrip multiboard_check netlist_check prompt_ai_translator prompt_schematic
      prompt_spec prompt_studio_ui release_jobset release_manifest review_anchors review_record route_quality
      session_copper variant_fab_export verify_gerber_netlist visual_report)
    configure_file(tools/${script}.py setup/tools/${script}.py COPYONLY)
  endforeach()
  foreach(resource IN LISTS setup_plugin)
    get_filename_component(name "${resource}" NAME)
    configure_file("${resource}" "setup/kicad_plugin/hyperroute_ipc/${name}" COPYONLY)
  endforeach()
  configure_file(rules/pic_programmer-rules.kicad_pcb setup/starter.kicad_pcb COPYONLY)
  if(CMAKE_CONFIGURATION_TYPES OR APPLE)
    add_custom_command(TARGET hyperroute-gui POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_BINARY_DIR}/setup"
              "$<TARGET_FILE_DIR:hyperroute-gui>/setup" VERBATIM)
  endif()
  kr_gui_local_ai(hyperroute-gui)
  target_compile_definitions(hyperroute-gui PRIVATE KR_HAS_IMGUI=1)
  target_include_directories(hyperroute-gui PRIVATE src)
  if(MSVC)
    target_compile_options(hyperroute-gui PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(hyperroute-gui PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(KR_WERROR)
      target_compile_options(hyperroute-gui PRIVATE /WX)
    endif()
  else()
    target_compile_options(hyperroute-gui PRIVATE -Wall -Wextra -Wpedantic)
    if(KR_WERROR)
      target_compile_options(hyperroute-gui PRIVATE -Werror)
    endif()
  endif()
  if(WIN32)
    target_sources(hyperroute-gui PRIVATE src/gui_icon.rc)
    target_link_libraries(hyperroute-gui PRIVATE d3d11 dxgi d3dcompiler dxguid dwmapi comdlg32 ole32 shell32 comctl32)
  elseif(APPLE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(KR_ICONUTIL iconutil REQUIRED)
    set(kr_iconset "${CMAKE_CURRENT_BINARY_DIR}/HyperRoute.iconset")
    set(kr_icns "${CMAKE_CURRENT_BINARY_DIR}/HyperRoute.icns")
    add_custom_command(OUTPUT "${kr_icns}"
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gui_icon.py" --iconset "${kr_iconset}"
      COMMAND "${KR_ICONUTIL}" -c icns -o "${kr_icns}" "${kr_iconset}"
      DEPENDS tools/gui_icon.py
      VERBATIM)
    target_sources(hyperroute-gui PRIVATE "${kr_icns}")
    set_source_files_properties("${kr_icns}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(hyperroute-gui PROPERTIES
      MACOSX_BUNDLE TRUE
      MACOSX_BUNDLE_BUNDLE_NAME HyperRoute
      MACOSX_BUNDLE_GUI_IDENTIFIER com.github.lfarrand.hyperroute.gui
      MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
      MACOSX_BUNDLE_ICON_FILE HyperRoute.icns)
  endif()
  install(TARGETS hyperroute-gui RUNTIME DESTINATION bin BUNDLE DESTINATION . COMPONENT GUI)
endif()

if(KR_REPRODUCIBLE_BUILD)
  # Remove build paths, timestamps, and non-deterministic linker metadata (plan item 316).
  # Map the source directory and the build directory to fixed virtual prefixes.
  set(_kr_repro_bins hyperroute hyperroute-ai-worker)
  if(TARGET hyperroute-gui)
    list(APPEND _kr_repro_bins hyperroute-gui)
  endif()
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}" _kr_src_native)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_BINARY_DIR}" _kr_bin_native)
    # MSVC applies the first matching /pathmap prefix. Put the build path before the source path
    # so a build directory inside the source tree maps to "build" instead of "src/<build-dir>".
    set(_kr_repro_msvc_compile
      /experimental:deterministic
      "/pathmap:${_kr_bin_native}=build"
      "/pathmap:${_kr_src_native}=src"
    )
    target_compile_options(kr_core PUBLIC ${_kr_repro_msvc_compile})
    foreach(_kr_target kr_worker_io kr_ai_native hyperroute-ai-worker)
      target_compile_options(${_kr_target} PRIVATE ${_kr_repro_msvc_compile})
    endforeach()
    set_property(TARGET kr_core APPEND PROPERTY STATIC_LIBRARY_OPTIONS /Brepro)
    if(TARGET kr_imgui)
      target_compile_options(kr_imgui PRIVATE ${_kr_repro_msvc_compile})
      set_property(TARGET kr_imgui APPEND PROPERTY STATIC_LIBRARY_OPTIONS /Brepro)
    endif()
    foreach(_kr_target IN LISTS _kr_repro_bins)
      target_link_options(${_kr_target} PRIVATE
        /experimental:deterministic
        /Brepro
        /NOCOFFGRPINFO
        "/PDBALTPATH:$<TARGET_FILE_BASE_NAME:${_kr_target}>.pdb"
      )
    endforeach()
  elseif(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_kr_repro_clangcl_compile
      "/clang:-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=src"
      "/clang:-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=build"
    )
    target_compile_options(kr_core PUBLIC ${_kr_repro_clangcl_compile})
    foreach(_kr_target kr_worker_io kr_ai_native hyperroute-ai-worker)
      target_compile_options(${_kr_target} PRIVATE ${_kr_repro_clangcl_compile})
    endforeach()
    if(TARGET kr_imgui)
      target_compile_options(kr_imgui PRIVATE ${_kr_repro_clangcl_compile})
    endif()
    foreach(_kr_target IN LISTS _kr_repro_bins)
      target_link_options(${_kr_target} PRIVATE
        /Brepro
        "/PDBALTPATH:$<TARGET_FILE_BASE_NAME:${_kr_target}>.pdb"
      )
    endforeach()
  else()
    # GCC applies the last matching -ffile-prefix-map prefix and Clang applies the longest match.
    # Put the source path before the build path so an in-tree build directory maps to "build".
    set(_kr_repro_posix_compile
      "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=src"
      "-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=build"
    )
    target_compile_options(kr_core PUBLIC ${_kr_repro_posix_compile})
    foreach(_kr_target kr_worker_io kr_ai_native hyperroute-ai-worker)
      target_compile_options(${_kr_target} PRIVATE ${_kr_repro_posix_compile})
    endforeach()
    if(TARGET kr_imgui)
      target_compile_options(kr_imgui PRIVATE ${_kr_repro_posix_compile})
    endif()
    if(APPLE)
      if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
        set(CMAKE_CXX_ARCHIVE_CREATE "\"${CMAKE_COMMAND}\" -E env ZERO_AR_DATE=1 <CMAKE_AR> qc <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_CXX_ARCHIVE_FINISH "\"${CMAKE_COMMAND}\" -E env ZERO_AR_DATE=1 <CMAKE_RANLIB> <TARGET>")
      endif()
      foreach(_kr_target IN LISTS _kr_repro_bins)
        # Modern macOS arm64 dyld aborts (-6 / SIGABRT) binaries without LC_UUID, so
        # keep Apple ld's default deterministic content-hash LC_UUID alongside -oso_prefix.
        target_link_options(${_kr_target} PRIVATE
          "-Wl,-oso_prefix,${CMAKE_CURRENT_BINARY_DIR}/"
        )
      endforeach()
    elseif(NOT WIN32)
      set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
      set(CMAKE_CXX_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
      foreach(_kr_target IN LISTS _kr_repro_bins)
        target_link_options(${_kr_target} PRIVATE -Wl,--build-id=none)
      endforeach()
    endif()
  endif()
endif()
if(KR_NATIVE_GPU)
  add_subdirectory(experiments/native_gpu)
endif()
if(KR_GPU2_SCREEN OR KR_GPU_ESCAPE_MACROS)
  add_subdirectory(experiments/gpu_bga)
endif()

if(KR_LTO OR NOT KR_PGO STREQUAL "OFF")
  # MSVC's profile-guided build needs whole-program optimisation; for the others it is what the
  # brief asks to be measured with the profile.
  include(CheckIPOSupported)
  check_ipo_supported(RESULT kr_ipo OUTPUT kr_ipo_why LANGUAGES CXX)
  if(NOT kr_ipo)
    message(FATAL_ERROR "KR_LTO / KR_PGO need link-time optimisation, which this toolchain lacks: ${kr_ipo_why}")
  endif()
  set_property(TARGET kr_core PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
endif()

if(NOT KR_PGO STREQUAL "OFF")
  if(NOT KR_PGO STREQUAL "GENERATE" AND NOT KR_PGO STREQUAL "USE")
    message(FATAL_ERROR "KR_PGO is OFF, GENERATE or USE (got '${KR_PGO}')")
  endif()
  if(KR_PGO_DATA STREQUAL "")
    message(FATAL_ERROR "KR_PGO=${KR_PGO} needs KR_PGO_DATA")
  endif()
  if(KR_COVERAGE OR KR_FUZZ)
    message(FATAL_ERROR "KR_PGO does not combine with KR_COVERAGE or KR_FUZZ")
  endif()
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # cl: the profile lives in a .pgd beside nothing in particular, so it is named. The
    # instrumented program needs pgort140.dll on PATH (a developer prompt has it).
    if(KR_PGO STREQUAL "GENERATE")
      target_link_options(hyperroute PRIVATE /LTCG "/GENPROFILE:PGD=${KR_PGO_DATA}")
    else()
      target_link_options(hyperroute PRIVATE /LTCG "/USEPROFILE:PGD=${KR_PGO_DATA}")
    endif()
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # Counters are updated atomically: the router is multithreaded, and plain counters lose
    # counts where threads collide. The floating-point settings are untouched.
    if(KR_PGO STREQUAL "GENERATE")
      set(kr_pgo_flags "-fprofile-generate=${KR_PGO_DATA}" -fprofile-update=atomic)
      set(kr_pgo_link "-fprofile-generate=${KR_PGO_DATA}")
    else()
      # A function the training runs never reached is not an error.
      set(kr_pgo_flags "-fprofile-use=${KR_PGO_DATA}" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
      set(kr_pgo_link "")
    endif()
    if(MSVC)
      # clang-cl spells the compile options through /clang:. It gets no link option: CMake
      # runs the linker itself here (lld-link or link.exe), which rejects a /clang: option,
      # and the instrumented objects already name the profile runtime for the linker.
      list(TRANSFORM kr_pgo_flags PREPEND "/clang:")
      set(kr_pgo_link "")
    endif()
    target_compile_options(kr_core PRIVATE ${kr_pgo_flags})
    target_compile_options(hyperroute PRIVATE ${kr_pgo_flags})
    target_link_options(kr_core INTERFACE ${kr_pgo_link})
  else()  # GCC
    if(KR_PGO STREQUAL "GENERATE")
      set(kr_pgo_flags -fprofile-generate "-fprofile-dir=${KR_PGO_DATA}" -fprofile-update=atomic)
      set(kr_pgo_link -fprofile-generate)
    else()
      set(kr_pgo_flags -fprofile-use "-fprofile-dir=${KR_PGO_DATA}" -fprofile-correction -Wno-missing-profile)
      set(kr_pgo_link "")
    endif()
    target_compile_options(kr_core PRIVATE ${kr_pgo_flags})
    target_compile_options(hyperroute PRIVATE ${kr_pgo_flags})
    target_link_options(kr_core INTERFACE ${kr_pgo_link})
  endif()
endif()

if(KR_MIMALLOC)
  # The program's operator new and delete only (src/main.cpp); the tests and the library keep
  # the default allocator, and the grid arrays go to the operating system through
  # src/page_alloc.cpp either way.
  include(FetchContent)
  set(MI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
  set(MI_BUILD_OBJECT OFF CACHE BOOL "" FORCE)
  set(MI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(MI_OVERRIDE OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(mimalloc GIT_REPOSITORY https://github.com/microsoft/mimalloc.git GIT_TAG v3.7.0 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(mimalloc)
  target_link_libraries(hyperroute PRIVATE mimalloc-static)
  target_compile_definitions(hyperroute PRIVATE KR_MIMALLOC=1)
endif()
install(TARGETS hyperroute RUNTIME DESTINATION bin)
install(TARGETS kr_studio_patch RUNTIME DESTINATION bin)

if(KR_BUILD_TESTS OR KR_FUZZ)
  add_executable(fuzz_kicad_pcb fuzz/fuzz_kicad_pcb.cpp)
  kr_link_core(fuzz_kicad_pcb)
endif()
if(KR_BUILD_TESTS AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # The libFuzzer harnesses link with Clang's libFuzzer only. Compile them with GCC, so that
  # their diagnostics are seen (plan items 220 and 314).
  add_library(fuzz_dsn_compile OBJECT fuzz/fuzz_dsn.cpp)
  kr_link_core(fuzz_dsn_compile)
  add_library(fuzz_hr_assets_compile OBJECT fuzz/fuzz_hr_assets.cpp)
  target_link_libraries(fuzz_hr_assets_compile PRIVATE kr_hr_assets)
  add_library(fuzz_altium_reader_compile OBJECT fuzz/fuzz_altium_reader.cpp)
  kr_link_core(fuzz_altium_reader_compile)
  add_library(fuzz_allegro_reader_compile OBJECT fuzz/fuzz_allegro_reader.cpp)
  kr_link_core(fuzz_allegro_reader_compile)
  add_library(fuzz_gerber_reader_compile OBJECT fuzz/fuzz_gerber_reader.cpp)
  kr_link_core(fuzz_gerber_reader_compile)
  add_library(fuzz_easyeda_pro_compile OBJECT fuzz/fuzz_easyeda_pro.cpp)
  kr_link_core(fuzz_easyeda_pro_compile)
endif()

if(KR_BUILD_TESTS)
  enable_testing()
  foreach(hip_option KR_ENABLE_GPU_MIS_HIP KR_GPU_ESCAPE_MACROS)
    foreach(mode IN ITEMS detect missing)
      set(sdk "${kr_hip_root}")
      if(mode STREQUAL "missing")
        set(sdk "${CMAKE_CURRENT_BINARY_DIR}/missing-hip-sdk")
      endif()
      add_test(NAME configure_${hip_option}_${mode} COMMAND "${CMAKE_COMMAND}"
        "-Dsource=${PROJECT_SOURCE_DIR}" "-Dbinary=${CMAKE_CURRENT_BINARY_DIR}/${hip_option}-${mode}"
        "-Dgenerator=${CMAKE_GENERATOR}" "-Dplatform=${CMAKE_GENERATOR_PLATFORM}" "-Dtoolset=${CMAKE_GENERATOR_TOOLSET}"
        "-Dcxx_compiler=${CMAKE_CXX_COMPILER}"
        "-Doption=${hip_option}" "-Dsdk=${sdk}" "-Dmissing=$<STREQUAL:${mode},missing>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/hip_configure.cmake")
    endforeach()
  endforeach()
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME python_datasheet_extractor COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/python/test_datasheet_extractor.py")
    set_tests_properties(python_datasheet_extractor PROPERTIES
      ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>" TIMEOUT 120)
  endif()
  if(KR_GPU2_SCREEN)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME gpu2_scores COMMAND kr_gpu2_screen --scores)
    add_test(NAME gpu2_synthetic COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/experiments/gpu_bga/check.py" "$<TARGET_FILE:kr_gpu2_screen>"
      "${CMAKE_CURRENT_BINARY_DIR}/gpu2-boards")
  endif()
  if(KR_NATIVE_GPU)
    add_test(NAME native_gpu_deferred COMMAND hr_gpu_check --deferred)
    set_tests_properties(native_gpu_deferred PROPERTIES ENVIRONMENT "HR_GPU_DEFER_INIT=1;HR_GPU_ENGINE=auto")
    add_test(NAME native_gpu_hardware COMMAND hr_gpu_check auto)
    if(KR_GPU_ENGINES STREQUAL "emulated")
      find_package(Python3 COMPONENTS Interpreter REQUIRED)
      add_test(NAME native_gpu_variants COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/python/test_native_gpu_variants.py")
      set_tests_properties(native_gpu_variants PROPERTIES ENVIRONMENT
        "KR_ROUTER=$<TARGET_FILE:hyperroute>;KR_GPU_CHECK=$<TARGET_FILE:hr_gpu_check>")
    endif()
    if(TARGET hr_metal_error_check)
      add_test(NAME native_metal_encoder_failure COMMAND hr_metal_error_check)
    endif()
  endif()
  find_package(Catch2 3 QUIET)
  if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)
  endif()
  add_subdirectory(tests)
  target_sources(kr_tests PRIVATE tests/test_cut_capacity.cpp)
  target_sources(kr_tests PRIVATE tests/test_solder_thermal_jumper_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_variant_i2c_startup_audit.cpp)
  if(TARGET kr_gui_tests)
    target_sources(kr_gui_tests PRIVATE
      src/gui_keymap.cpp
      src/gui_desktop.cpp
    src/gui_thermal_figure_panel.cpp
      src/gui_padstack_panel.cpp
      tests/test_gui_padstack_panel.cpp
      src/gui_daily_ergonomics_panel.cpp
      tests/test_gui_daily_ergonomics_panel.cpp
      src/gui_ghost_review.cpp
      src/gui_command_bar.cpp
      src/gui_local_ai_panel.cpp
      src/gui_order_check_panel.cpp
      src/gui_output_job_panel.cpp
      tests/test_output_job_controller.cpp
      src/gui_multiboard_systems_page.cpp
      src/gui_onboarding_wizard.cpp
      src/gui_enclosure_studio.cpp
      src/gui_studio.cpp
      src/gui_fast_placement_panel.cpp
      src/gui_schematic_subsheet_nav.cpp
      tests/test_gui_local_ai_panel.cpp
      tests/test_gui_detour_via.cpp
      tests/test_gui_datasheet_digitizer.cpp
      tests/test_gui_bench_diag.cpp
      tests/test_gui_build_replay.cpp
      tests/test_order_file_gate.cpp
      tests/test_gui_multiboard_systems_page.cpp
      tests/test_gui_onboarding_wizard.cpp
      tests/test_enclosure_code_mode.cpp
      tests/test_gui_fast_placement_panel.cpp
      tests/test_gui_schematic_subsheet_nav.cpp)
    target_compile_definitions(kr_gui_tests PRIVATE KR_HAS_IMGUI=1)
    kr_gui_local_ai(kr_gui_tests)
    find_package(OpenSSL 1.1.1 QUIET COMPONENTS Crypto)
    if(OpenSSL_FOUND)
      target_link_libraries(kr_gui_tests PRIVATE OpenSSL::Crypto)
      set_source_files_properties(tests/test_order_file_gate.cpp TARGET_DIRECTORY kr_gui_tests
        PROPERTIES COMPILE_DEFINITIONS KR_TEST_ED25519=1)
    endif()
    set_property(SOURCE tests/test_gui_local_ai_panel.cpp tests/test_gui_datasheet_digitizer.cpp tests/test_gui_bench_diag.cpp TARGET_DIRECTORY kr_gui_tests APPEND PROPERTY
      COMPILE_DEFINITIONS KR_NATIVE_WORKER="$<TARGET_FILE:hyperroute-ai-worker>")
    if(MSVC)
      target_compile_options(kr_gui_tests PRIVATE /W4 /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
    endif()
    if(WIN32)
      target_link_libraries(kr_gui_tests PRIVATE comctl32)
    endif()
  endif()
  add_executable(test_hr_asset_format tests/test_hr_asset_format.cpp)
  target_link_libraries(test_hr_asset_format PRIVATE kr_hr_assets Catch2::Catch2WithMain)
  target_compile_definitions(test_hr_asset_format PRIVATE KR_ASSET_CLI="$<TARGET_FILE:hyperroute-asset>"
    KR_ASSET_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/hr_asset_corpus")
  add_dependencies(test_hr_asset_format hyperroute-asset)
  if(MSVC)
    target_compile_options(test_hr_asset_format PRIVATE /W4 /bigobj /utf-8 $<$<BOOL:${KR_WERROR}>:/WX>)
  else()
    target_compile_options(test_hr_asset_format PRIVATE -Wall -Wextra $<$<BOOL:${KR_WERROR}>:-Werror>)
  endif()
  add_test(NAME test_hr_asset_format COMMAND test_hr_asset_format)
  target_sources(kr_tests PRIVATE tests/test_connector_pin_function_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_probe_instrument_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_non_pad_aperture_verify.cpp)
  target_sources(kr_tests PRIVATE tests/test_copper_legalize.cpp)
  target_sources(kr_tests PRIVATE tests/test_antenna_intent.cpp)
  target_sources(kr_tests PRIVATE tests/test_coax_launch_synth.cpp)
  target_sources(kr_tests PRIVATE tests/test_pcb_antenna_synth.cpp)
  target_sources(kr_tests PRIVATE tests/test_antenna_placement.cpp)
  target_sources(kr_tests PRIVATE tests/test_dual_limit_drc.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_dual_limit_drc.cpp TARGET_DIRECTORY kr_tests APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_discrete_antenna_assembly.cpp)
  target_sources(kr_tests PRIVATE tests/test_antenna_tee_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_cold_board_bringup_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_rf_frontend_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_poc_choke_ladder_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_pns_shove.cpp)
  target_sources(kr_tests PRIVATE tests/test_insulation_3d_z.cpp)
  target_sources(kr_tests PRIVATE tests/test_loop_removal.cpp)
  target_sources(kr_tests PRIVATE tests/test_gui_interactive_router.cpp)
  target_sources(kr_tests PRIVATE tests/test_stackup_dispersion.cpp)
  target_sources(kr_tests PRIVATE tests/test_rf_matching_synth.cpp)
  target_sources(kr_tests PRIVATE tests/test_patch_array_synth.cpp)
  target_sources(kr_tests PRIVATE tests/test_nfc_coil_synth.cpp)
  target_sources(kr_tests PRIVATE tests/test_mimo_coexistence.cpp)
  target_sources(kr_tests PRIVATE tests/test_ipc_d356a.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_ipc_d356a.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_compliance_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_wire_antenna_mom.cpp)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME python_wire_antenna_nec2 COMMAND "${Python3_EXECUTABLE}"
             "${CMAKE_CURRENT_SOURCE_DIR}/tests/python/test_wire_antenna_nec2.py")
    set_tests_properties(python_wire_antenna_nec2 PROPERTIES
                         ENVIRONMENT "KR_WIRE_ANTENNA=$<TARGET_FILE:kr_wire_antenna>")
  endif()
  target_sources(kr_tests PRIVATE tests/test_antenna_detuning.cpp)
  target_sources(kr_tests PRIVATE tests/test_via_transition_synth.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_via_transition_synth.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_interactive_gloss.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_interactive_gloss.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_hdi_lamination.cpp)
  target_sources(kr_tests PRIVATE tests/test_decap_optimizer.cpp)
  target_sources(kr_tests PRIVATE tests/test_monte_carlo_yield.cpp tests/test_spice_wca_opt.cpp)
  target_sources(kr_tests PRIVATE tests/test_fiber_weave.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_fiber_weave.cpp TARGET_DIRECTORY kr_tests APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_antenna_coopt.cpp)
  target_sources(kr_tests PRIVATE tests/test_fab_padstack.cpp)
  target_sources(kr_tests PRIVATE tests/test_schematic_harnesses.cpp)
  target_sources(kr_tests PRIVATE tests/test_fpga_pin_exchange.cpp)
  target_sources(kr_tests PRIVATE tests/test_msl_reflow_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_serdes_com.cpp)
  target_sources(kr_tests PRIVATE tests/test_hs_reach_repeater_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_protocol_compliance.cpp)
  target_sources(kr_tests PRIVATE tests/test_eco_reqif_governance.cpp)
  target_sources(kr_tests PRIVATE tests/test_sar_prescreen.cpp)
  target_sources(kr_tests PRIVATE tests/test_schematic_lod.cpp)
  target_sources(kr_tests PRIVATE tests/test_rf_regulatory_ota.cpp)
  target_sources(kr_tests PRIVATE tests/test_external_schematic_import.cpp)
  target_sources(kr_tests PRIVATE tests/test_live_process_rules.cpp)
  target_sources(kr_tests PRIVATE tests/test_live_dfx_engine.cpp)
  target_sources(kr_tests PRIVATE tests/test_live_dfx_kicad.cpp)
  target_sources(kr_tests PRIVATE tests/test_board_cavities_inlays.cpp)
  target_sources(kr_tests PRIVATE tests/test_board_reliability_mech.cpp)
  target_sources(kr_tests PRIVATE tests/test_plm_bom_reconcile.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_plm_bom_reconcile.cpp TARGET_DIRECTORY kr_tests
                 APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_ai_remediation_loop.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_ai_remediation_loop.cpp TARGET_DIRECTORY kr_tests APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_factory_process_dfm.cpp)
  target_sources(kr_tests PRIVATE tests/test_cam_compare_aoi_audit.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_factory_process_dfm.cpp TARGET_DIRECTORY kr_tests APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_component_derating.cpp tests/test_capacitor_aging_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_fuse_copper_footprint_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_where_used_eol.cpp)
  target_sources(kr_tests PRIVATE tests/test_em3d_radiation.cpp)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME python_em3d_radiation COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/python/test_em3d_radiation.py")
  endif()
  target_sources(kr_tests PRIVATE tests/test_stencil_tooling.cpp)
  target_sources(kr_tests PRIVATE tests/test_tooling_fixture_replay.cpp)
  target_sources(kr_tests PRIVATE tests/test_constraint_workbook.cpp)
  target_sources(kr_tests PRIVATE tests/test_silk_refdes_placer.cpp)
  target_sources(kr_tests PRIVATE tests/test_smt_feeder_planner.cpp)
  target_sources(kr_tests PRIVATE tests/test_gerber_x3.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_gerber_x3.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_fmeda_safety.cpp)
  target_sources(kr_tests PRIVATE tests/test_panel_packing_opt.cpp)
  target_sources(kr_tests PRIVATE tests/test_mixed_signal_cosim.cpp tests/test_support_circuit_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_legacy_ascii_pcb_import.cpp)
  target_sources(kr_tests PRIVATE tests/test_test_program_gen.cpp)
  target_sources(kr_tests PRIVATE tests/test_multi_unit_reannotate.cpp)
  target_sources(kr_tests PRIVATE tests/test_package_codesign.cpp)
  target_sources(kr_tests PRIVATE tests/test_ecxml_thermal_cfd.cpp)
  target_sources(kr_tests PRIVATE tests/test_harness_3d_router.cpp)
  target_sources(kr_tests PRIVATE tests/test_gui_hud_presets.cpp)
  target_sources(kr_tests PRIVATE tests/test_command_predictor.cpp)
  target_sources(kr_tests PRIVATE tests/test_em3d_field_slices.cpp)
  target_sources(kr_tests PRIVATE tests/test_inductor_stray_field_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_cable_shield_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_collab_oplog.cpp)
  target_sources(kr_tests PRIVATE tests/test_verification_scorecard.cpp)
  target_sources(kr_tests PRIVATE tests/test_gui_thermal_overlay.cpp)
  target_sources(kr_tests PRIVATE tests/test_gui_thermal_figure.cpp)
  target_sources(kr_tests PRIVATE tests/test_supplier_dfm_loop.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_supplier_dfm_loop.cpp TARGET_DIRECTORY kr_tests
                 APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_parts_db_binding.cpp)
  target_sources(kr_tests PRIVATE tests/test_part_library_workflow.cpp)
  target_sources(kr_tests PRIVATE tests/test_parametric_enclosure.cpp)
  target_sources(kr_tests PRIVATE tests/test_rigid_flex_fold.cpp)
  target_sources(kr_tests PRIVATE tests/test_multiboard_eco_prop.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_multiboard_eco_prop.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_reliability_preflight_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_physics_revision_diff.cpp)
  target_sources(kr_tests PRIVATE tests/test_harness_nailboard.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_harness_nailboard.cpp TARGET_DIRECTORY kr_tests
                 APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_gui_telemetry_tokens.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_provenance_ledger.cpp)
  target_sources(kr_tests PRIVATE tests/test_assembly_view_3d.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_autofix_studio_bridge.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_tool_reasoning_loop.cpp)
  target_sources(kr_tests PRIVATE tests/test_inductive_sensor_synth.cpp)
  target_sources(kr_tests PRIVATE tests/test_mcad_interactive_bridge.cpp)
  target_sources(kr_tests PRIVATE tests/test_editor_extension_api.cpp)
  if(MSVC)
    set_property(SOURCE tests/test_editor_extension_api.cpp TARGET_DIRECTORY kr_tests
      APPEND PROPERTY COMPILE_OPTIONS /W4)
  endif()
  if(WIN32)
    add_executable(kr_extension_fixture tests/test_editor_extension_api.cpp)
    target_compile_definitions(kr_extension_fixture PRIVATE KR_EXTENSION_FIXTURE_MAIN)
    add_custom_command(TARGET kr_extension_fixture POST_BUILD
      COMMAND icacls "$<TARGET_FILE:kr_extension_fixture>" /grant "*S-1-15-2-1:RX" VERBATIM)
    if(MSVC)
      target_compile_options(kr_extension_fixture PRIVATE /W4 $<$<BOOL:${KR_WERROR}>:/WX>)
    endif()
    add_dependencies(kr_tests kr_extension_fixture)
    set_property(SOURCE tests/test_editor_extension_api.cpp TARGET_DIRECTORY kr_tests
      APPEND PROPERTY COMPILE_DEFINITIONS "KR_EXTENSION_FIXTURE=\"$<TARGET_FILE:kr_extension_fixture>\"")
  endif()
  target_sources(kr_tests PRIVATE tests/test_ai_copilot_controller.cpp)
  target_sources(kr_tests PRIVATE tests/test_local_ai_model_manager.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_project_memory.cpp)
  set_source_files_properties(tests/test_ai_project_memory.cpp TARGET_DIRECTORY kr_tests
    PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/W4>")
  target_sources(kr_tests PRIVATE tests/test_emc_system_receiver.cpp)
  target_sources(kr_tests PRIVATE tests/test_backpower_audit.cpp)
  target_sources(kr_tests PRIVATE tests/test_circuit_crate.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_circuit_crate.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_power_tree_smt.cpp)
  target_sources(kr_tests PRIVATE tests/test_hrproof.cpp)
  add_dependencies(kr_tests hrproof-verify)
  target_sources(kr_tests PRIVATE tests/test_sleep_leakage.cpp)
  target_sources(kr_tests PRIVATE tests/test_mcu_cosim_bridge.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_mcu_cosim_bridge.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_ai_vlm_board_critique.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_house_style_learner.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_ambient_coach.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_native_runtime.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_hrpack_bundle.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_prompt_refiner.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_first_run_qa.cpp)
  target_sources(kr_tests PRIVATE tests/test_native_pdf_datasheet.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_spatial_tools.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_engineering_workflows.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_native_worker.cpp src/gui_ai_worker.cpp)
  target_link_libraries(kr_tests PRIVATE kr_ai_native kr_autopilot)
  add_dependencies(kr_tests hyperroute-ai-worker)
  if(MSVC)
    set_property(SOURCE tests/test_ai_native_worker.cpp TARGET_DIRECTORY kr_tests APPEND PROPERTY COMPILE_OPTIONS /utf-8 /W4)
  endif()
  set_property(SOURCE tests/test_ai_native_worker.cpp TARGET_DIRECTORY kr_tests APPEND PROPERTY
    COMPILE_DEFINITIONS "KR_NATIVE_WORKER=\"$<TARGET_FILE:hyperroute-ai-worker>\"")
  target_sources(kr_tests PRIVATE tests/test_ai_watch_review_pack.cpp)
  target_sources(kr_tests PRIVATE src/gui_order_check_panel.cpp tests/test_order_file_gate.cpp)
  target_sources(kr_tests PRIVATE src/gui_multiboard_systems_page.cpp tests/test_gui_multiboard_systems_page.cpp)
  target_sources(kr_tests PRIVATE src/gui_onboarding_wizard.cpp tests/test_gui_onboarding_wizard.cpp)
  target_sources(kr_tests PRIVATE src/gui_enclosure_studio.cpp tests/test_enclosure_code_mode.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_enclosure_code_mode.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "/W4")
  endif()
  target_sources(kr_tests PRIVATE src/gui_fast_placement_panel.cpp tests/test_gui_fast_placement_panel.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_gui_fast_placement_panel.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "/W4")
  endif()
  target_sources(kr_tests PRIVATE src/gui_schematic_subsheet_nav.cpp tests/test_gui_schematic_subsheet_nav.cpp)
  # Exercise the host signature callbacks with a real key when available.
  find_package(OpenSSL 1.1.1 QUIET COMPONENTS Crypto)
  if(OpenSSL_FOUND)
    target_link_libraries(kr_tests PRIVATE OpenSSL::Crypto)
    set_source_files_properties(tests/test_ai_autopilot_and_house_memory.cpp tests/test_ai_watch_review_pack.cpp tests/test_order_file_gate.cpp
      TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_DEFINITIONS KR_TEST_ED25519=1)
  endif()
  target_sources(kr_tests PRIVATE tests/test_ai_kv_offload_manager.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_moe_offload_planner.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_ai_moe_offload_planner.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS /W4)
  endif()
  target_sources(kr_tests PRIVATE tests/test_ai_routing_guidance.cpp)
  target_sources(kr_tests PRIVATE tests/test_ai_kv_quant_planner.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_ai_kv_quant_planner.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "/W4")
  endif()
  target_sources(kr_tests PRIVATE tests/test_ai_flm_npu_provider.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_ai_flm_npu_provider.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "/W4")
  endif()
  target_sources(kr_tests PRIVATE tests/test_studio_gpu_path_tracer.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_studio_gpu_path_tracer.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "/W4")
  endif()
  target_sources(kr_tests PRIVATE tests/test_easyeda_project_converter.cpp)
  if(MSVC)
    set_source_files_properties(tests/test_easyeda_project_converter.cpp TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "/W4")
  endif()
  if(KR_FDTD_METAL)
    target_compile_definitions(kr_tests PRIVATE KR_FDTD_METAL=1)
    target_sources(kr_tests PRIVATE tests/test_fdtd_metal.mm)
    set_source_files_properties(tests/test_fdtd_metal.mm TARGET_DIRECTORY kr_tests PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(kr_tests PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  endif()
  if(KR_EXACT_SIMD_NEON)
    target_compile_definitions(kr_tests PRIVATE KR_EXACT_SIMD_NEON=1)
  endif()
endif()

if(KR_FUZZ)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "KR_FUZZ needs Clang (libFuzzer)")
  endif()
  # The library must be instrumented too, for coverage-guided fuzzing and the sanitizers.
  # -fno-sanitize-recover: undefined behaviour stops the run, as in CI's sanitizers job. Without
  # it UBSan prints a report and the harness carries on and exits 0.
  target_compile_options(kr_core PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined)
  target_link_options(kr_core PUBLIC -fsanitize=address,undefined)
  target_compile_options(fuzz_kicad_pcb PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined)
  add_subdirectory(fuzz)
endif()
