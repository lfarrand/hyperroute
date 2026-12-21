// SPDX-License-Identifier: AGPL-3.0-or-later
// The probe uses the coordinate conversions in the loop and the earlier private cache merge.
#include "place_route_loop.cpp"
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kr;

void check(bool valid, const std::string& message) {
    if (!valid) throw std::runtime_error(message);
}

void compare_poses(const PlacerBoard& a, const PlacerBoard& b) {
    check(a.parts.size() == b.parts.size(), "part count changed");
    for (std::size_t i = 0; i < a.parts.size(); ++i) {
        const auto& x = a.parts[i];
        const auto& y = b.parts[i];
        check(x.ref == y.ref && x.pos_um.x == y.pos_um.x && x.pos_um.y == y.pos_um.y &&
              x.side == y.side && x.angle_deg == y.angle_deg, "pose changed: " + x.ref);
    }
}

void inspect(const std::string& path, const PartDataCache& cache) {
    const auto name = std::filesystem::path(path).stem().string();
    const auto pcb = read_kicad_pcb_file(path);
    std::string source;
#ifdef BEFORE
    const auto specs = merge_part_thermal_specs(pcb, &cache, nullptr, {}, 25, source);
#else
    PlaceRouteLoopOptions loop;
    loop.part_data_cache = &cache;
    const auto specs = placement_part_thermal_specs(pcb, loop, nullptr, source);
#endif
    for (const auto& s : specs) check(s.power_w == 0, "unexpected load: " + s.ref);
    const auto placement = extract_placement_board(pcb);
    auto board = build_placer_board_from_placement(placement, pcb);
    check(board.has_valid_outline(), "missing outline: " + name);
#ifndef BEFORE
    std::map<std::string, PartQueryKey> keys;
    for (const auto& q : extract_board_part_queries(pcb)) {
        const auto* rec = cache.peek(q);
        if (!rec || rec->not_found) continue;
        for (const auto& ref : q.references) keys.emplace(ref, q);
    }
    auto native = ThermalDcBoard::from_kicad_pcb(pcb);
    native.domain_um = flip_box_y(board.outline_bbox());
    native.thermal_outline_um = flip_poly_y(board.outline_um);
    for (const auto& cut : board.cutouts_um) native.thermal_cutouts_um.push_back(flip_poly_y(cut));
    std::map<std::string, int> pads, exposed;
    for (const auto& spec : specs) {
        if (!spec.temp_limit_c && !spec.theta_ja_c_per_w && !spec.package.theta_jb_c_per_w &&
            !spec.package.theta_jc_c_per_w) continue;
        const auto it = std::find_if(pcb.footprints.begin(), pcb.footprints.end(),
                                    [&](const auto& f) { return f.reference == spec.ref; });
        check(it != pcb.footprints.end(), "missing footprint: " + spec.ref);
        PartHeatSource hs;
        hs.ref = spec.ref;
        pads.emplace(hs.ref, 0);  // Keep off-board pads in the solve too.
        hs.package = spec.package;
        hs.layer = it->layer == "B.Cu" ? native.stackup.num_layers() - 1 : 0;
        for (const auto& pad : native.pads) {
            if (pad.ref != hs.ref) continue;
            hs.footprint_um.add(pad.shape_um.bbox());
            if (pad.layer != hs.layer && !(pad.top_layer >= 0 && pad.top_layer <= hs.layer &&
                                           hs.layer <= pad.bot_layer)) continue;
            const double area = solid_union_area({pad.shape_um});
            if (area > 0 && std::isfinite(area) &&
                point_in_polygon(pad.center_um, native.thermal_outline_um) &&
                std::none_of(native.thermal_cutouts_um.begin(), native.thermal_cutouts_um.end(),
                             [&](const auto& cut) { return point_in_polygon(pad.center_um, cut); })) {
                ++pads[hs.ref];
                if (pad.exposed) ++exposed[hs.ref];
            }
        }
        native.heat_sources.push_back(hs);
    }
    check(native.heat_sources.empty() == (name == "multichannel_mixer"),
          "unexpected cache coverage on " + name);
    native.tracks.clear();
    native.vias.clear();
    native.pours.clear();
    std::erase_if(native.pads, [&](const auto& p) { return !pads.count(p.ref); });
    const auto options = PlaceRouteLoopOptions{}.thermal_dc_options;
    // Compare the cache, no board resistance, no case resistance and no pads.
    for (int mode = 0; !native.heat_sources.empty() && mode < 4; ++mode) {
        auto control = native;
        if (mode == 3) control.pads.clear();
        for (auto& hs : control.heat_sources) {
            if (mode == 1) hs.package.theta_jb_c_per_w.reset();
            if (mode == 2) hs.package.theta_jc_c_per_w.reset();
        }
        const auto result = solve_thermal_steady(control, options);
        check(result.ok, name + " solve: " + result.error);
        check(result.packages.size() == control.heat_sources.size(), "missing results");
        for (std::size_t i = 0; i < result.packages.size(); ++i) {
            const auto& hs = control.heat_sources[i];
            const auto& pkg = result.packages[i];
            const bool junction = mode != 3 && pads[hs.ref] && hs.package.theta_jb_c_per_w;
            check(pkg.junction_rise_c.has_value() == junction &&
                  pkg.case_rise_c.has_value() == (junction && hs.package.theta_jc_c_per_w) &&
                  pkg.exposed == (junction && exposed[hs.ref]) &&
                  pkg.junction_rise_c.value_or(0) == 0 && pkg.case_rise_c.value_or(0) == 0 &&
                  pkg.to_board_w == 0 && pkg.to_air_w == 0, "wrong model: " + hs.ref);
            if (mode != 0) continue;
            const auto& key = keys.at(hs.ref);
            std::cout << name << ',' << hs.ref << ',' << key.mpn << ',' << key.footprint_name
                      << ',';
            if (hs.package.theta_jb_c_per_w) std::cout << *hs.package.theta_jb_c_per_w;
            std::cout << ',';
            if (hs.package.theta_jc_c_per_w) std::cout << *hs.package.theta_jc_c_per_w;
            std::cout << ',' << pads[hs.ref] << ',' << exposed[hs.ref] << ','
                      << (junction ? "junction_pads" : "footprint_flux") << '\n';
        }
    }
#endif
    if (!name.starts_with("multichannel_mixer")) return;
    const auto cls = classify_placement_parts(placement, PlacementMode::Missing);
    check(cls.ok, cls.error_message);
    const std::set<std::string> movable(cls.movable_refs.begin(), cls.movable_refs.end());
    for (auto& part : board.parts) {
        if (!movable.count(part.ref)) part.locked = true;
    }
    PlacerOptions opt;
    opt.mode = movable.empty() ? PlacerMode::Off : PlacerMode::All;
    // Item 49 first round without a project, inferences or overrides.
    opt.outline_margin_um = 600;
    ThermalPlacementCopperModel copper;
    const auto layers = pcb.copper_layer_names();
    copper.stackup = ThermalDcStackup::from_kicad_stackup(pcb.stackup, layers);
    copper.layer_copper_fill_fraction.assign(layers.size(), 0.5);
    const auto base = place_board(board, {}, opt);
    std::cerr << name << " parts=" << board.parts.size() << " movable=" << movable.size()
              << " ok=" << base.ok << " legal=" << base.report.legality.ok
              << " violations=" << base.report.legality.violations.size()
              << " overlaps=" << base.report.legality.courtyard_overlap_count
              << " out=" << base.report.legality.out_of_bounds_count << " error=" << base.report.error
              << " saved_hpwl_um=" << compute_weighted_hpwl(board)
              << " final_hpwl_um=" << base.report.final_weighted_hpwl_um << '\n';
    const auto kernel = build_thermal_placement_kernel(board, copper);
    check(kernel.ok, kernel.error);
    // The last placement control removes all part data.
    for (int mode = 0; mode < 4; ++mode) {
        auto parts = specs;
        if (mode == 3) parts.clear();
#ifdef BEFORE
        if (mode == 1 || mode == 2) continue;
#else
        for (auto& s : parts) {
            if (mode == 1) s.package.theta_jb_c_per_w.reset();
            if (mode == 2) s.package.theta_jc_c_per_w.reset();
        }
#endif
        const auto placed = place_board_with_thermals(board, parts, {}, opt, copper);
        check(placed.ok == base.ok && placed.report.used_zero_power_fast_path &&
              placed.report.legality.ok == base.report.legality.ok &&
              placed.report.legality.violations.size() == base.report.legality.violations.size() &&
              placed.report.hpwl_um == base.report.final_weighted_hpwl_um &&
              placed.report.final_thermal_penalty == 0, "different zero-power placement");
        compare_poses(placed.board, base.board);
        const auto corr = compute_full_solver_correction(board, parts, kernel, copper);
        check(corr.valid, "missing full correction");
        const auto score = evaluate_thermal_superposition(board, parts, kernel, {}, &corr);
        check(score.ok && score.thermal_penalty == 0 && score.peak_rise_c == 0,
              "score: " + score.error);
        std::cerr << "mode=" << mode << " penalty=" << score.thermal_penalty
                  << " saved_hash=" << score.deterministic_hash
                  << " placed_hash=" << placed.report.deterministic_hash << '\n';
#ifndef BEFORE
        for (const auto& part : score.parts) {
            const auto found = pads.find(part.ref);
            const bool eligible = mode != 1 && mode != 3 && found != pads.end() && found->second > 0;
            check(bool(part.package && part.package->junction_rise_c) == eligible &&
                  bool(part.package && part.package->case_rise_c) == (eligible && mode != 2),
                  "wrong placement model: " + part.ref);
        }
#endif
    }
}
} // namespace

int main(int argc, char** argv) try {
    check(argc >= 3, "usage: probe CACHE BOARD...");
    kr::PartDataCache cache;
    std::string error;
    if (!cache.load_from_file(argv[1], &error)) throw std::runtime_error(error);
    std::cout << "board,ref,mpn,footprint,jb_c_per_w,jc_c_per_w,pads,marked,model\n";
    std::cerr << std::setprecision(17);
    for (int i = 2; i < argc; ++i) inspect(argv[i], cache);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
