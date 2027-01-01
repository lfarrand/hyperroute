// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone executable. An optional output directory receives the live DRC fixtures.
#include "kr/teardrops_parity.hpp"
#include "kr/input_sha256.hpp"

#include "strict_json.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kr;
using Reason = TeardropParitySkipReason;
using Options = TeardropParityOptions;
using Style = TeardropStyle;
using Mode = TeardropSizingMode;
using Op = TeardropOperation;
int checks = 0;

void check(bool ok, const char* expression, int line) {
    ++checks;
    if (!ok) throw std::runtime_error("line " + std::to_string(line) + " " + expression);
}
#define CHECK(x) check(bool(x), #x, __LINE__)

template <class F> void rejects(F f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        CHECK(true);
        return;
    }
    CHECK(false);
}

std::filesystem::path dir;
std::string read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

// The executable never contacts a service. With --live the installed KiCad
// CLI must be on PATH. Run in the fixture directory using fixed filenames.
void live_drc(const std::string& name, const std::string& original) {
    auto copy = name + "-refill.kicad_pcb";
    std::filesystem::copy_file(name + ".kicad_pcb", copy, std::filesystem::copy_options::overwrite_existing);
    auto cmd = "kicad-cli pcb drc --refill-zones --save-board --format json --exit-code-violations -o " + name +
               ".json " + copy;
    CHECK(std::system(cmd.c_str()) == 0);
    detail::JsonValue report;
    std::string error;
    CHECK(detail::StrictJsonParser(read_file(name + ".json")).parse(report, error));
    CHECK(report.obj_val.at("kicad_version").str_val == "10.0.9");
    for (auto key : {"violations", "unconnected_items", "schematic_parity"}) {
        const auto& entries = report.obj_val.at(key);
        CHECK(entries.kind == detail::JsonValue::Kind::Array && entries.arr_val.empty());
    }
    auto before = read_kicad_pcb(original);
    auto saved = read_kicad_pcb(read_file(copy));
    CHECK(saved.zones.size() == before.zones.size());
    CHECK(saved.segments.size() == before.segments.size());
    CHECK(saved.arcs.size() == before.arcs.size());
    if (name == "zone" || name == "arc" || name == "track") CHECK(preview_teardrops(saved.raw_text).added == 0);
    for (const auto& z : saved.zones)
        CHECK(!z.filled_polygons.empty());
    if (original.find("(locked yes)") != std::string::npos)
        CHECK(saved.raw_text.find("(locked yes)") != std::string::npos);
}

bool live_test = false;
void save(std::string name, const std::string& data) {
    if (dir.empty()) return;
    std::ofstream file(dir / (name + ".kicad_pcb"), std::ios::binary);
    file << data;
    file.close();
    CHECK(file.good());
    if (live_test) live_drc(name, data);
}

std::string change(std::string s, std::string_view from, std::string_view to) {
    auto pos = s.find(from);
    CHECK(pos != std::string::npos);
    return s.replace(pos, from.size(), to);
}

std::string board(const std::string& contents) {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)
         (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))
 (setup (pad_to_mask_clearance 0))
 (gr_rect (start 0 0) (end 30 60) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
 )" + contents +
           "\n)\n";
}

const std::string via = R"((via (at 5 5) (size 1.2) (drill 0.4) (layers "F.Cu" "B.Cu") (net "SIG")
 (uuid "10000000-0000-4000-8000-000000000001")))";
const std::string track = R"((segment (start 5 5) (end 15 5) (width 0.2) (layer "F.Cu") (net "SIG")
 (uuid "10000000-0000-4000-8000-000000000002")))";
const std::string pad = R"((footprint "Land" (layer "F.Cu") (at 15 5)
 (property "Reference" "J1" (at 0 -2) (layer "F.SilkS") (hide yes))
 (pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.5) (layers "*.Cu" "*.Mask")
 (net "SIG") (uuid "10000000-0000-4000-8000-000000000003"))))";
const std::string junctions = R"(
 (via blind (at 5 12) (size 1.2) (drill 0.4) (layers "F.Cu" "In1.Cu") (net "SIG"))
 (segment (start 5 12) (end 15 12) (width 0.2) (layer "In1.Cu") (net "SIG"))
 (via micro (at 15 12) (size 0.6) (drill 0.2) (layers "F.Cu" "In1.Cu") (net "SIG"))
 (segment (start 5 5) (end 5 12) (width 0.2) (layer "F.Cu") (net "SIG"))
 (segment (start 15 5) (end 15 12) (width 0.2) (layer "F.Cu") (net "SIG"))
 (via (at 5 20) (size 1.2) (drill 0.4) (layers "F.Cu" "B.Cu") (net "SIG"))
 (arc (start 5 20) (mid 10 19) (end 15 20) (width 0.2) (layer "F.Cu") (net "SIG"))
 (footprint "SMD" (layer "F.Cu") (at 15 20)
 (property "Reference" "J2" (at 0 -2) (layer "F.SilkS") (hide yes))
 (pad "1" smd roundrect (at 0 0) (size 1.5 1.2) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.2) (net "SIG")))
 (segment (start 5 5) (end 5 20) (width 0.2) (layer "B.Cu") (net "SIG"))
 (segment (start 5 28) (end 15 28) (width 0.3) (layer "F.Cu") (net "LOOP"))
 (segment (start 10 28) (end 10 33) (width 0.2) (layer "F.Cu") (net "LOOP"))
 (segment (start 5 40) (end 10 40) (width 1) (layer "F.Cu") (net "LOOP"))
 (segment (start 10 40) (end 15 40) (width 0.2) (layer "F.Cu") (net "LOOP"))
 (segment (start 5 28) (end 5 40) (width 0.2) (layer "F.Cu") (net "LOOP"))
 (segment (start 15 28) (end 15 40) (width 0.2) (layer "F.Cu") (net "LOOP"))
 (segment (start 10 33) (end 12 33) (width 0.2) (layer "F.Cu") (net "LOOP"))
 (segment (start 12 33) (end 12 35) (width 0.2) (layer "F.Cu") (net "LOOP"))
 (segment (start 12 35) (end 10 33) (width 0.2) (layer "F.Cu") (net "LOOP"))
)";
const std::string obstacle = R"((segment (start 5.85 5.52) (end 8 5.52) (width 0.2) (layer "F.Cu") (net "OTHER")))";
const std::string simple = board(via + track);
const std::string multi = board(via + track + pad + junctions);

void verify(const TeardropParityPreview& p) {
    CHECK(p.before_sha256 == input_sha256(p.before));
    CHECK(p.after_sha256 == input_sha256(p.after));
    CHECK(p.added + p.skipped == p.junctions.size());
    CHECK(p.shrunk() + p.fitted_full_size == p.added);
    auto live = p.before;
    CHECK(p.apply(live));
    CHECK(live == p.after);
    CHECK(p.undo(live));
    CHECK(live == p.before);
    live += " ";
    CHECK(!p.apply(live));
    CHECK(!p.undo(live));
}

void lifecycle() {
    save("base", multi);
    auto live = multi;
    auto digest = input_sha256(live);
    for (auto style : {Style::Zone, Style::Arc, Style::Track}) {
        TeardropPropertiesDialog dialog;
        auto& o = dialog.options;
        o.style = style;
        if (style == Style::Arc) o.sizing = Mode::PercentageOfDiameter;
        if (style == Style::Track) {
            o.sizing = Mode::AbsoluteDimension;
            o.width_mm = 0.55;
        }
        auto p = dialog.preview(live);
        std::string name = style == Style::Arc ? "arc" : style == Style::Track ? "track" : "zone";
        save(name, p.after);
        const auto split = change(multi, "(start 5 28) (end 15 28)",
            "(start 5 28) (end 10 28) (width 0.3) (layer \"F.Cu\") (net \"LOOP\")) "
            "(segment (start 10 28) (end 15 28)");
        auto split_fit = dialog.preview(split);
        CHECK(split_fit.added == 14);
        save(name + "-split", split_fit.after);
        CHECK(input_sha256(live) == digest);
        verify(p);
        CHECK(p.added == 14);
        CHECK(p.skipped == 0);
        CHECK(p.overlay.size() == p.added * (style == Style::Zone ? 1 : 2));
        auto parsed = read_kicad_pcb(p.after);
        if (style == Style::Zone) {
            CHECK(parsed.zones.size() == p.added);
            CHECK(p.after.find("(type track_end)") != std::string::npos);
        } else if (style == Style::Arc)
            CHECK(parsed.arcs.size() == 1 + 2 * p.added);
        else
            CHECK(parsed.segments.size() == read_kicad_pcb(live).segments.size() + 2 * p.added);
        int routed = 0, tees = 0, steps = 0;
        for (const auto& j : p.junctions) {
            if (j.contact_um.y == 20000 && j.layer == "F.Cu") {
                ++routed;
                CHECK(std::abs(j.tangent.y + 5. / 13) < 1e-8);
            }
            tees += j.target == TeardropTarget::TJunction;
            steps += j.target == TeardropTarget::WidthChange;
        }
        CHECK(routed == 2 && tees == 1 && steps == 1);
        auto exported = p.altium_records({5000, 5000});
        CHECK(exported.size() == p.overlay.size());
        if (style == Style::Zone) {
            CHECK(norm(std::get<AltiumRegion>(exported[0].primitive).outline_um.back()) == 0);
        } else if (style == Style::Track) {
            CHECK(std::get<AltiumTrack>(exported[0].primitive).end_um.y == 0);
        } else {
            auto& arc = std::get<AltiumArc>(exported[0].primitive);
            CHECK(arc.end_angle_deg == -std::get<AltiumArc>(p.overlay[0].primitive).start_angle_deg);
        }
        for (const auto& record : exported) {
            auto bytes = serialize_teardrop_record(record);
            CHECK(serialize_teardrop_record(deserialize_teardrop_record(bytes)) == bytes);
        }
        o.threads = 4;
        CHECK(dialog.preview(live).after == p.after);
        auto again = dialog.preview(p.after);
        CHECK(again.added == 0);
        CHECK(again.after == p.after);
        auto id = p.junctions.front().id;
        auto uuid = "(uuid \"" + id + "\")";
        auto locked = change(p.after, uuid, uuid + " (locked yes)");
        save(name + "-locked", locked);
        o.operation = Op::Update;
        o.curved_edges = true;
        o.best_length_ratio = 0.65;
        o.length_mm = 0.8;
        o.length_percent = 70;
        auto update = dialog.preview(locked);
        verify(update);
        CHECK(update.removed == p.added - 1 && update.added == p.added - 1);
        CHECK(update.after.find(uuid + " (locked yes)") != std::string::npos);
        save(name + "-update", update.after);
        o.operation = Op::Remove;
        auto remove = dialog.preview(update.after);
        verify(remove);
        CHECK(remove.removed == update.added);
        CHECK(remove.after.find(uuid + " (locked yes)") != std::string::npos);
        save(name + "-remove", remove.after);
        CHECK(dialog.preview(remove.after).after == remove.after);
    }
}

void channel() {
    Options o;
    o.adjust_to_fit = false;
    o.selected_uuids = {"10000000-0000-4000-8000-000000000001"};
    o.allowed_layers = {"F.Cu"};
    auto common = via + track + obstacle + R"(
 (via (at 15 5) (size 1.2) (drill 0.4) (layers "F.Cu" "B.Cu") (net "SIG"))
 (segment (start 5 5) (end 15 5) (width 0.2) (layer "B.Cu") (net "SIG"))
 (segment (start 5.85 5.52) (end 5.85 7) (width 0.2) (layer "F.Cu") (net "OTHER"))
 (segment (start 5.85 7) (end 8 5.52) (width 0.2) (layer "F.Cu") (net "OTHER"))
)";
    auto one = board(common);
    auto two = board(common + R"(
 (segment (start 5.85 4.48) (end 8 4.48) (width 0.2) (layer "F.Cu") (net "LOW"))
 (segment (start 5.85 4.48) (end 5.85 3) (width 0.2) (layer "F.Cu") (net "LOW"))
 (segment (start 5.85 3) (end 8 4.48) (width 0.2) (layer "F.Cu") (net "LOW"))
)");
    save("one-base", one);
    save("two-base", two);
    CHECK(preview_teardrops(one, o).junctions.at(0).skip == Reason::ClearanceForeignTrack);
    o.adjust_to_fit = true;
    auto asym = preview_teardrops(one, o);
    CHECK(asym.fitted_shrunk_asymmetric == 1);
    CHECK(asym.junctions[0].left_width_um < 600 && asym.junctions[0].right_width_um == 600);
    save("one-asym", asym.after);
    auto sym = preview_teardrops(two, o);
    CHECK(sym.fitted_shrunk_symmetric == 1);
    CHECK(sym.junctions[0].left_width_um == sym.junctions[0].right_width_um);
    save("two-sym", sym.after);
    o.allow_asymmetric_fit = false;
    CHECK(preview_teardrops(one, o).fitted_shrunk_symmetric == 1);
    o.force_teardrops = true;
    o.adjust_to_fit = false;
    for (auto style : {Style::Zone, Style::Arc, Style::Track}) {
        o.style = style;
        auto forced = preview_teardrops(one, o);
        CHECK(forced.added == 1);
        save("force-" + std::to_string(int(style)), forced.after);
        auto refusal = preview_teardrops(board(via + track + change(obstacle, "5.52", "5.12")), o);
        CHECK(refusal.added == 0);
        CHECK(refusal.before == refusal.after);
        // The existing board passes DRC. No fillet can meet the extra job clearance.
        auto strict = o;
        strict.min_clearance_um = 500;
        auto refused = preview_teardrops(one, strict);
        CHECK(refused.added == 0 && refused.after == one);
        CHECK(refused.junctions.front().skip == Reason::ClearanceForeignTrack);
        save("refused-" + std::to_string(int(style)), refused.after);
    }
}

void model() {
    CHECK(std::abs(teardrop_mil_to_mm(100) - 2.54) < 1e-12);
    std::set<std::string> keys, flags;
    for (auto& spec : teardrop_parity_option_specs()) {
        CHECK(keys.insert(spec.plan_key).second);
        CHECK(flags.insert(spec.cli_flag).second);
        CHECK(spec.cli_flag.starts_with("--teardrop-"));
        CHECK(!spec.gui_label.empty() && !spec.type.empty());
    }
    CHECK(keys.contains("force_teardrops") && keys.contains("allow_on_high_speed"));
    auto p = preview_teardrops(simple);
    auto npth = change(pad, "thru_hole", "np_thru_hole");
    CHECK(preview_teardrops(board(track + npth)).added == 0);
    Options points;
    points.enable_npth_testpoints = true;
    points.enable_smd_pads = false;
    CHECK(preview_teardrops(board(track + npth), points).added == 1);
    CHECK(p.added == 1 && p.junctions.front().length_um == 600);
    auto r = p.overlay.front();
    r.opaque = std::string("x\0\"\\\n", 5);
    auto& region = std::get<AltiumRegion>(r.primitive);
    region.locked = true;
    region.voids_um = {{{1, 2}, {3, 2}, {4, 5}}};
    auto bytes = serialize_teardrop_record(r);
    auto copy = deserialize_teardrop_record(bytes);
    CHECK(copy.locked() && copy.opaque == r.opaque);
    CHECK(serialize_teardrop_record(copy) == bytes);
    rejects([&] { deserialize_teardrop_record("TD1 3"); });
    rejects([&] { deserialize_teardrop_record(bytes + " junk"); });
    Options o;
    o.imported = {copy};
    CHECK(has_teardrop(o.imported, p.junctions[0].id));
    CHECK(preview_teardrops(simple, o).added == 0);
    o = {};
    o.project_json = R"({"board":{"design_settings":{"teardrop_parameters":[
        {"td_target_name":"td_rect_shape"},
        {"td_target_name":"td_round_shape","td_length_ratio":0.25,"td_height_ratio":0.75,
        "td_maxlen":0.22,"td_maxheight":0.8,"td_allow_use_two_tracks":false,
        "td_curve_segcount":6,"td_on_pad_in_zone":true,"td_width_to_size_filter_ratio":0.65}]}}})";
    auto inherited = preview_teardrops(simple, o);
    CHECK(inherited.junctions.at(0).length_um == 220);
    CHECK(inherited.junctions.at(0).left_width_um == 400);
    CHECK(std::get<AltiumRegion>(inherited.overlay.at(0).primitive).outline_um.size() == 15);
    auto local = change(via, "(uuid", R"((teardrops (enabled yes) (best_length_ratio 0.6) (max_length 1)
       (best_width_ratio 0.5) (max_width 1) (curved_edges no) (filter_ratio 0.7)
       (allow_two_segments yes) (prefer_zone_connections no)) (uuid)");
    auto overridden = preview_teardrops(board(local + track), o);
    CHECK(overridden.junctions.at(0).length_um == 720);
    CHECK(overridden.junctions.at(0).left_width_um == 300);
    auto defaults = o;
    defaults.project_json = R"({"board":{"design_settings":{"teardrop_options":[{"td_onvia":false,
      "td_onsmdpad":false,"td_onpthpad":false,"td_ontrackend":false,"td_onroundshapesonly":true}]}}})";
    CHECK(preview_teardrops(multi, defaults).added == 0);
    CHECK(preview_teardrops(board(local + track), defaults).added == 1);
    o.board_setup = false;
    CHECK(preview_teardrops(simple, o).after == p.after);
    auto disable = [](std::string s) { return change(s, "(uuid", "(teardrops (enabled no)) (uuid"); };
    CHECK(preview_teardrops(board(disable(via) + track + disable(pad)), o).added == 0);
    CHECK(preview_teardrops(board(disable(via) + track + pad), o).added == 1);
    CHECK(preview_teardrops(board(via + track + disable(pad)), o).added == 1);
    auto locals = preview_teardrops(board(disable(via) + track + disable(pad) + junctions));
    CHECK(locals.added == 9);
    save("overrides", locals.after);
    o = {};
    o.filter_ratio = 0.1;
    CHECK(preview_teardrops(simple, o).junctions.at(0).skip == Reason::FilterRatio);
    o.only_when_needed = false;
    CHECK(preview_teardrops(simple, o).added == 1);
    o.best_width_ratio = 0.1;
    CHECK(preview_teardrops(simple, o).junctions.at(0).skip == Reason::TooNarrow);
    o.min_width_mm = 0.5;
    o.min_length_mm = 0.8;
    auto floors = preview_teardrops(simple, o);
    CHECK(floors.junctions[0].length_um == 800 && floors.junctions[0].left_width_um == 250);
    o.min_width_mm = 3;
    CHECK(preview_teardrops(simple, o).added == 0);
    o.length_mm = -1;
    rejects([&] { preview_teardrops(simple, o); });
    o = {};
    auto split = board(via + change(track, "end 15", "end 5.61") +
                       R"((segment (start 5.61 5) (end 10 5) (width 0.2) (layer "F.Cu") (net "SIG")))");
    CHECK(preview_teardrops(split, o).added == 1);
    o.allow_two_segments = false;
    CHECK(preview_teardrops(split, o).junctions.at(0).skip == Reason::TooShort);
    for (auto shape : {"circle", "rect", "oval", "roundrect"}) {
        auto test = change(change(pad, "circle", shape), "drill 0.5", "drill 0.5 (offset 0.2 0)");
        if (std::string_view(shape) == "roundrect") test = change(test, "(size", "(roundrect_rratio 0.25) (size");
        auto pos = change(track, "end 15", "end 15.2");
        auto land = preview_teardrops(board(pos + test));
        CHECK(land.added == 1);
        CHECK(land.junctions.front().contact_um.x == 15200);
        auto poly = std::get<AltiumRegion>(land.overlay.at(0).primitive).outline_um;
        CHECK(poly.back().x == 15200);
    }
}

void filters() {
    Options o;
    o.layer_scope = LayerScope::InnerOnly;
    CHECK(preview_teardrops(multi, o).added == 2);
    o.enable_microvias = false;
    CHECK(preview_teardrops(multi, o).added == 1);
    o.enable_blind_buried_vias = false;
    CHECK(preview_teardrops(multi, o).added == 0);
    o = {};
    o.layer_scope = LayerScope::OuterOnly;
    CHECK(preview_teardrops(multi, o).added == 12);
    o.layer_scope = LayerScope::Explicit;
    CHECK(preview_teardrops(multi, o).added == 0);
    o.allowed_layers = {"B.Cu"};
    CHECK(preview_teardrops(multi, o).added == 2);
    o.enable_through_vias = false;
    CHECK(preview_teardrops(multi, o).added == 0);
    o = {};
    o.net_allowlist = {"LOOP"};
    CHECK(preview_teardrops(multi, o).added == 2);
    o.enable_t_junctions = false;
    CHECK(preview_teardrops(multi, o).added == 1);
    o.width_change_min_ratio = 5;
    CHECK(preview_teardrops(multi, o).added == 0);
    o = {};
    o.net_denylist = {"SIG"};
    CHECK(preview_teardrops(multi, o).added == 2);
    o = {};
    o.footprint_allowlist = {"J1"};
    CHECK(preview_teardrops(multi, o).added == 2);
    o.enable_pth_pads = false;
    CHECK(preview_teardrops(multi, o).added == 0);
    o.footprint_allowlist = {"J2"};
    CHECK(preview_teardrops(multi, o).added == 1);
    o.enable_rect_custom_pads = false;
    CHECK(preview_teardrops(multi, o).added == 0);
    o = {};
    o.region_bbox_um = Box{4999, 4999, 5000, 5000};
    o.selected_uuids = {"10000000-0000-4000-8000-000000000002"};
    CHECK(preview_teardrops(multi, o).added == 1);
    o.region_bbox_um = Box{5001, 4999, 9000, 9000};
    CHECK(preview_teardrops(multi, o).added == 0);
    o = {};
    KiCadDesignRules rules;
    KiCadNetClass cls;
    cls.name = "BUS";
    cls.clearance_um = 220;
    rules.net_classes = {cls};
    KiCadLayerConstraint layer;
    layer.min_clearance_um = 210;
    rules.layer_constraints.push_back(layer);
    rules.netclass_assignments = {{"SIG", {"BUS"}}};
    o.net_class_allowlist = {"BUS"};
    CHECK(preview_teardrops(multi, o, &rules).added == 12);
    o.impedance_classes = {"BUS"};
    CHECK(preview_teardrops(simple, o, &rules).junctions.front().skip == Reason::ProtectedHighSpeedNet);
    const auto existing = preview_teardrops(multi).after;
    for (auto action : {Op::Update, Op::Remove}) {
        auto protected_edit = o;
        protected_edit.style = Style::Arc;
        protected_edit.operation = action;
        CHECK(preview_teardrops(existing, protected_edit, &rules).after == existing);
        protected_edit.net_class_allowlist.clear();
        protected_edit.impedance_classes.clear();
        protected_edit.length_matched_nets = {"SIG"};
        protected_edit.differential_nets = {"LOOP"};
        CHECK(preview_teardrops(existing, protected_edit).after == existing);
    }
    o.allow_on_high_speed = true;
    CHECK(preview_teardrops(simple, o, &rules).added == 1);
    o = {};
    rules.net_classes.front().tuning_profile = "length";
    CHECK(preview_teardrops(simple, o, &rules).added == 0);
    rules.net_classes.clear();
    rules.netclass_assignments = {{"SIG", {"USB 90ohm"}}};
    CHECK(preview_teardrops(simple, o, &rules).added == 0);
    rules = {};
    KiCadDruRule rule;
    rule.condition = "A.NetName == 'SIG'";
    for (auto kind : {"clearance", "hole_clearance", "edge_clearance", "skew"}) {
        KiCadDruConstraint c;
        c.kind = kind;
        c.min_um = 100;
        rule.constraints.push_back(c);
    }
    rules.custom_rules.push_back(rule);
    CHECK(preview_teardrops(simple, o, &rules).added == 0);
    auto pair = board(change(via, "SIG", "USB_P") + change(track, "SIG", "USB_P") + change(obstacle, "OTHER", "USB_N"));
    CHECK(preview_teardrops(pair, o).junctions.at(0).skip == Reason::ProtectedHighSpeedNet);
    o.allow_on_high_speed = true;
    CHECK(preview_teardrops(pair, o).added == 1);
    for (auto tag : {&Options::differential_nets, &Options::length_matched_nets, &Options::delay_matched_nets}) {
        o = {};
        (o.*tag).insert("SIG");
        CHECK(preview_teardrops(simple, o).added == 0);
        o.allow_on_high_speed = true;
        CHECK(preview_teardrops(simple, o).added == 1);
    }
}

void pour_and_clearances() {
    const std::string polygon = R"((polygon (pts (xy 3 3) (xy 7 3) (xy 7 7) (xy 3 7))))";
    auto zone = R"((zone (net "SIG") (layer "F.Cu") (connect_pads yes (clearance 0.2)) )" + polygon + ")";
    auto test = [&](const std::string& item, Options opt = {}) {
        auto p = preview_teardrops(board(via + track + item), opt);
        return p.junctions.at(0).skip;
    };
    CHECK(test(zone) == Reason::ZoneConnection);
    const auto poured = board(via + track + pad + junctions + zone);
    const auto preferred = preview_teardrops(poured);
    CHECK(preferred.added == 12);
    save("pour", preferred.after);
    Options o;
    o.td_onpadinzone = true;
    CHECK(!test(zone, o));
    o.td_onpadinzone = false;
    o.prefer_zone_connections = false;
    CHECK(!test(zone, o));
    const auto explicit_drops = preview_teardrops(poured, o);
    CHECK(explicit_drops.added == 14);
    save("pour-override", explicit_drops.after);
    auto thermal = change(zone, "pads yes", "pads");
    CHECK(!test(thermal));
    auto filled = change(thermal, polygon, polygon + change(polygon, "polygon", "filled_polygon (layer \"F.Cu\")"));
    CHECK(test(filled) == Reason::ZoneConnection);
    CHECK(!test(change(thermal, "F.Cu", "B.Cu")));
    auto foreign = change(filled, "SIG", "OTHER");
    CHECK(test(foreign) == Reason::ClearanceForeignZone);
    CHECK(test(change(zone, "SIG", "OTHER")) == Reason::ClearanceForeignZone);
    auto keepout = change(zone, "(net \"SIG\")", "(keepout (tracks not_allowed))");
    CHECK(test(keepout) == Reason::ClearanceKeepout);
    CHECK(test("(footprint \"area\" (layer \"F.Cu\") (at 0 0) " + change(keepout, "(layer ", "(layers ") + ")") ==
          Reason::ClearanceKeepout);
    CHECK(test(R"((gr_line (start 5.55 4) (end 5.55 8) (layer "F.Cu") (stroke (width 0.2) (type default))))") ==
          Reason::ClearanceGraphicCopper);
    CHECK(test(R"((gr_circle (center 5 5) (end 5.9 5) (layer "Edge.Cuts") (stroke (width 0.05) (type default))))") ==
          Reason::ClearanceBoardEdge);
    CHECK(test(R"((via (at 5.7 5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "OTHER")))") ==
          Reason::ClearanceForeignVia);
    CHECK(test(R"((arc (start 6 4) (mid 5.8 5) (end 6 6) (width 0.2) (layer "F.Cu") (net "OTHER")))") ==
          Reason::ClearanceForeignTrack);
    auto land = change(change(pad, "15 5", "5.7 5"), "SIG", "OTHER");
    CHECK(test(land) == Reason::ClearanceForeignPad);
    CHECK(test(change(land, "*.Cu", "B.Cu")) == Reason::ClearanceHole);
    o = {};
    o.style = Style::Arc;
    CHECK(test(obstacle, o) != Reason::UnsupportedGeometry);
    CHECK(test(R"((arc (start 6 4) (mid 5.8 5) (end 6 6) (width 0.2) (layer "F.Cu") (net "OTHER")))", o) ==
          Reason::ClearanceForeignTrack);
    CHECK(test(R"((gr_text "No bounds" (at 6 5) (layer "F.Cu")))") == Reason::UnsupportedGeometry);
}

void preservation() {
    auto original = preview_teardrops(simple);
    auto moved = change(original.after, "(zone\n  (net \"SIG\")", "(zone\n  (net \"OTHER\")");
    rejects([&] { preview_teardrops(moved); });
    CHECK(original.enabled_legacy_teardrops);
    auto flag = change(simple, "(thickness 1.6)", "(thickness 1.6) (legacy_teardrops no)");
    auto manual = preview_teardrops(flag);
    verify(manual);
    CHECK(manual.after.find("(legacy_teardrops yes)") != std::string::npos);
    CHECK(!preview_teardrops(manual.after).enabled_legacy_teardrops);
    Options same;
    same.operation = Op::Update;
    CHECK(preview_teardrops(manual.after, same).after == manual.after);
    same.operation = Op::Remove;
    CHECK(preview_teardrops(manual.after, same).after == change(flag, "teardrops no", "teardrops yes"));
    auto native = change(original.after, original.junctions[0].id, "00000000-0000-4000-8000-000000000123");
    auto locked = change(native, "(zone", "(zone (locked yes)");
    CHECK(preview_teardrops(native).added == 0);
    Options o;
    o.operation = Op::Update;
    CHECK(preview_teardrops(locked, o).after == locked);
    CHECK(preview_teardrops(native, o).removed == 1);
    o.operation = Op::Remove;
    CHECK(preview_teardrops(locked, o).after == locked);
    auto orphan = change(native, track, "");
    CHECK(preview_teardrops(orphan, o).removed == 1);
    o.net_denylist = {"SIG"};
    CHECK(preview_teardrops(orphan, o).after == orphan);
    o = {};
    auto all = preview_teardrops(multi);
    o.selected_uuids = {all.junctions[0].id};
    o.operation = Op::Remove;
    CHECK(preview_teardrops(all.after, o).removed == 1);
    o = {};
    o.style = Style::Arc;
    auto arcs = preview_teardrops(simple, o);
    for (auto& drop : arcs.overlay) {
        const auto& a = std::get<AltiumArc>(drop.primitive);
        CHECK(std::abs(norm(a.center_um - Vec2{5000, 5000}) - (500 + a.radius_um)) < 0.01);
        CHECK(std::abs(std::abs(a.center_um.y - 5000) - a.radius_um) < 0.01);
    }
    auto member = change(arcs.after, "(arc ", "(arc (locked yes) ");
    o.operation = Op::Remove;
    CHECK(preview_teardrops(member, o).after == member);
    auto bad = arcs;
    bad.after += " ";
    auto live = simple;
    CHECK(!bad.apply(live));
    CHECK(live == simple);
    CHECK(preview_teardrops(board("")).after == board(""));
}

} // namespace
int main(int argc, char** argv) {
    if (argc > 1) {
        dir = argv[1];
        std::filesystem::create_directories(dir);
    }
    if (argc > 2 && std::string_view(argv[2]) == "--live") {
        std::filesystem::current_path(dir);
        dir = ".";
        live_test = true;
    }
    try {
        lifecycle();
        channel();
        model();
        filters();
        pour_and_clearances();
        preservation();
        std::cout << checks << " checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
