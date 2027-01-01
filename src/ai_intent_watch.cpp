// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/ai_intent_watch.hpp"
#include "kr/ai_hw_fw_copilot.hpp"
#include "kr/checkpoint.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/insulation.hpp"
#include "kr/portable_from_chars.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace kr::ai_design {
namespace {
using std::string;
namespace fs = std::filesystem;

string optional_file(const fs::path& path, bool allow_empty = false) {
    if (!fs::exists(path)) return {};
    std::ifstream in(path, std::ios::binary);
    std::ostringstream data;
    data << in.rdbuf();
    if (!in.is_open() || (!allow_empty && !data) || in.bad()) throw std::runtime_error("Cannot read the project file.");
    return data.str();
}

Reading zone(const KiCadPcb& pcb, const Requirement& r) {
    auto points = r.polygon_nm;
    if (points.size() == 2) {
        auto a = points.front(), b = points.back();
        points = {a, {b.x, a.y}, b, {a.x, b.y}};
    }
    std::vector<Vec2> vertices;
    for (auto p : points) vertices.push_back({double(p.x) / 1000, double(p.y) / 1000});
    const auto region = Shape::polygon(vertices);
    const auto layers = pcb.copper_layer_names();
    for (const auto& layer : r.layers)
        if (std::find(layers.begin(), layers.end(), layer) == layers.end()) return {};
    for (const auto& arc : pcb.arcs)
        if (r.excluded_nets.contains(arc.net_name)) return {};
    for (const auto& z : pcb.zones)
        if (r.excluded_nets.contains(z.net_name)) return {};
    Reading result;
    result.contacts = 0;
    auto unseen = r.excluded_nets;
    auto check = [&](const string& net, const string& layer, const Shape& shape, Vec2 at) {
        unseen.erase(net);
        if (!r.layers.contains(layer) || !r.excluded_nets.contains(net)) return;
        if (dist_shape_shape(region, shape) <= 0) {
            if (!*result.contacts)
                result.anchor = {layer, {}, net, std::llround(at.x), std::llround(at.y)};
            ++*result.contacts;
        }
    };
    for (const auto& s : pcb.segments)
        check(s.net_name, s.layer, Shape::capsule(s.start_um, s.end_um, s.width_um / 2), s.start_um);
    for (const auto& via : pcb.vias) {
        if (via.span_layers.empty() && r.excluded_nets.contains(via.net_name)) return {};
        for (const auto& layer : via.span_layers)
            check(via.net_name, layer, Shape::circle(via.position_um, via.size_um / 2), via.position_um);
    }
    for (const auto& f : pcb.footprints)
        for (const auto& pad : f.pads) {
            if (!r.excluded_nets.contains(pad.net_name)) continue;
            if (pad.copper_layers.empty() || (pad.pad_shape != "circle" && pad.pad_shape != "rect" &&
                                               pad.pad_shape != "oval")) return {};
            for (const auto& layer : pad.copper_layers)
                check(pad.net_name, layer, pad.copper_shape_world(), pad.position_um);
        }
    if (!unseen.empty() || !pcb.warnings.empty()) return {};
    return result;
}

Reading strap(const ExtractedSchematicNetlist& sheet, const Requirement& r) {
    Reading result;
    for (const auto& c : sheet.components)
        for (const auto& p : c.pins) {
            if (c.dnp || c.reference + "." + p.number != r.object) continue;
            if (!result.state.empty()) return {};
            auto net = std::string_view(p.net_name);
            if (net.starts_with('/')) net.remove_prefix(1);
            if (net == "GND") result.state = "low";
            else if (net == "VDD" || net == "VCC") result.state = "high";
            else return {};
            result.anchor = {"schematic", c.reference, p.net_name};
        }
    return result;
}

Reading insulation_distance(const InsulationReport& audit, const Requirement& r) {
    const string key = r.metric == Metric::MinCreepageNm ? "creepage" : "clearance";
    for (const auto& pair : audit.pairs) {
        if (pair.a + ":" + pair.b != r.object || pair.records.size() != 1) continue;
        const auto& record = pair.records.front();
        if (record.standard != r.standard || record.working_voltage_v != double(r.working_mv) / 1000)
            return {};
        for (const auto& check : pair.checks) {
            if (check.requirement != key || check.result == InsulationResult::Unknown ||
                !check.measured_mm) continue;
            const auto nm = *check.measured_mm * 1e6;
            if (nm >= 0 && nm <= 3e9)
                return {{"surface", r.object, {}}, static_cast<std::int64_t>(std::floor(nm)), {}, {}};
        }
    }
    return {};
}

std::optional<double> property(const KiCadSExpr& node, const string& name) {
    std::optional<double> value;
    for (const auto* item : node.find_all("property")) {
        if (item->atom_at(1) != name) continue;
        const auto text = item->atom_at(2);
        double v;
        auto end = text.data() + text.size();
        auto parsed = from_chars_double(text.data(), end, v);
        if (value || parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(v))
            throw std::invalid_argument("Invalid thermal property " + name);
        value = v;
    }
    return value;
}

Reading temperature(const KiCadPcb& pcb, const Requirement& r) {
    auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    std::optional<size_t> index;
    std::optional<double> ambient;
    for (size_t i = 0; i < board.heat_sources.size(); ++i) {
        auto& heat = board.heat_sources[i];
        const auto* fp = pcb.find_footprint(heat.ref);
        if (!fp || fp->pads.empty()) return {};
        const auto& node = pcb.root.items.at(fp->top_level_index);
        const auto air = property(node, "HR_Ambient_C");
        if (!air || *air < -273.15 || (ambient && *air != *ambient)) return {};
        ambient = air;
        heat.package.theta_jb_c_per_w = property(node, "HR_ThetaJB_C_per_W");
        heat.package.theta_jc_c_per_w = property(node, "HR_ThetaJC_C_per_W");
        if (!heat.package.valid() || !heat.package.theta_jb_c_per_w) return {};
        if (heat.ref == r.object) {
            if (index) return {};
            index = i;
        }
    }
    if (!index || !ambient) return {};
    board.materials.ambient_c = *ambient;
    const auto solution = solve_thermal_steady(board);
    if (!solution.ok) throw std::invalid_argument(solution.error);
    const auto& part = solution.packages.at(*index);
    auto rise = r.metric == Metric::MaxJunctionMc ? part.junction_rise_c : part.case_rise_c;
    if (r.metric == Metric::MaxAmbientMc) rise = 0;
    if (!rise) return {};
    const double mc = std::ceil((*ambient + *rise) * 1000);
    if (!std::isfinite(mc) || mc < -273150 || mc > 1e9) return {};
    return {{"thermal", r.object, {}}, static_cast<std::int64_t>(mc), {}, {}};
}

string digest(const GhostDiffPreview& preview) {
    return input_sha256(preview.delta().json());
}
} // namespace

Revision local_inputs(const fs::path& directory) {
    return {{}, {}, optional_file(directory / "pinmux.c", true),
            optional_file(directory / insulation_filename, true)};
}

Reading safety_distance(const dru_author::Board& board, std::string_view deck, const Requirement& r) {
    const string key = r.metric == Metric::MinCreepageNm ? "creepage" : "clearance";
    dru_author::Inspector inspector(board, {}, deck);
    Reading result;
    for (size_t i = 0; i < board.objects.size(); ++i) {
        const auto& a = board.objects[i];
        if (!board.nets.contains(a.net) || !board.nets.at(a.net).classes.contains(r.object)) continue;
        for (size_t j = 0; j < board.objects.size(); ++j) {
            const auto& b = board.objects[j];
            if (a.net == b.net || a.layer != b.layer || b.kind == dru_author::Kind::Marker) continue;
            const auto pair = board.distances.find(std::minmax(i, j));
            if (pair == board.distances.end() || !pair->second.actual_nm.contains(key)) return {};
            auto value = pair->second.actual_nm.at(key);
            if (value < 0 || (!deck.empty() && !inspector.explain(i, key, {}, j).winner)) return {};
            if (!result.value || value < *result.value) {
                result.anchor = {a.layer, {}, a.net};
                result.value = value;
            }
        }
    }
    return result;
}

IntentReport watch_intent(const IntentContract& contract, const Revision& revision,
                          const MeasureIntent& solver) {
    std::optional<KiCadPcb> pcb;
    std::optional<ExtractedSchematicNetlist> sheet;
    std::optional<InsulationReport> safety;
    return check_intent(contract, revision, [&](const Revision& rev, const Requirement& pin) -> Reading {
        try {
            if (solver) {
                auto sample = solver(rev, pin);
                if (sample.value || !sample.state.empty() || sample.copper || sample.contacts) return sample;
            }
            if (pin.metric == Metric::MinClearanceNm || pin.metric == Metric::MinCreepageNm) {
                if (rev.insulation.empty()) return {};
                if (!pcb) pcb = read_kicad_pcb(rev.board);
                if (!safety) safety = audit_insulation(*pcb, parse_insulation_json(rev.insulation));
                return insulation_distance(*safety, pin);
            }
            if (pin.metric >= Metric::MaxJunctionMc && pin.metric <= Metric::MaxAmbientMc) {
                if (!pcb) pcb = read_kicad_pcb(rev.board);
                return temperature(*pcb, pin);
            }
            if (pin.metric == Metric::Keepout || pin.metric == Metric::QuietAnalog) {
                if (!pcb) pcb = read_kicad_pcb(rev.board);
                return zone(*pcb, pin);
            }
            if (pin.metric == Metric::Pinmux) {
                auto signal = bringup::configured_signal({"pinmux.c", rev.firmware}, pin.object);
                if (signal) return {{"firmware", pin.object, {}}, {}, *signal, {}};
            }
            if (pin.metric == Metric::BootPolarity && !rev.schematic.empty()) {
                if (!sheet) sheet = extract_schematic_netlist_memory("root.kicad_sch",
                                                       {{"root.kicad_sch", rev.schematic}});
                return strap(*sheet, pin);
            }
            return {};
        } catch (const std::exception& error) {
            Reading unavailable;
            unavailable.reason = error.what();
            return unavailable;
        }
    });
}

void submit_intent(AiWatchController::Pass& pass, const IntentReport& report) {
    for (const auto& [id, result] : report) {
        if (!result.pill) continue;
        const auto& p = *result.pill;
        WatchAdvisory row;
        row.rule = "Intent Drift";
        row.object = id;
        row.net = p.anchor.net;
        row.layer = p.anchor.layer;
        row.location = {double(p.anchor.x_um), double(p.anchor.y_um)};
        row.note = "Intent Drift " + id + " / " + p.object + " " + p.metric + " measured " +
                   p.measured + ", required " + p.limit;
        row.critical = true;
        row.evidence = WatchEvidence::SolverVerified;
        row.confidence = 1;
        row.geometry_fingerprint = result.verification_sha256;
        pass.submit(pass.dirty(), std::move(row));
    }
}

IntentFix verify_intent_fix(const IntentContract& c, const string& id, const GhostDiffPreview& preview,
                            const GhostDesign& a, const GhostDesign& b, const Revision& inputs,
                            const MeasureIntent& solver) {
    const auto& delta = preview.delta();
    if (!preview.can_accept() || !delta.complete || delta.drc_after != 0 ||
        delta.before_sha256 != a.sha256() || delta.after_sha256 != b.sha256())
        throw std::invalid_argument("Check the Ghost Fix on the current copies.");
    Revision old{a.pcb, a.schematic, inputs.firmware, inputs.insulation};
    Revision next{b.pcb, b.schematic, inputs.firmware, inputs.insulation};
    auto before = watch_intent(c, old, solver);
    auto after = watch_intent(c, next, solver);
    if (!before.at(id).pill || after.at(id).assessment != Assessment::Pass)
        throw std::invalid_argument("The Ghost Fix must correct the specified drift.");
    for (const auto& [key, item] : before)
        if ((item.assessment == Assessment::Pass && after.at(key).assessment != Assessment::Pass) ||
            (item.assessment == Assessment::Drift && after.at(key).assessment == Assessment::Unassessed) ||
            (item.assessment != Assessment::Drift && after.at(key).pill))
            throw std::invalid_argument("The Ghost Fix puts another requirement at risk.");
    const auto handle = digest(preview);
    before.at(id).pill->fix = GhostFix{handle, old.board_sha256(), next.board_sha256(), true};
    return {id, old.digest(), next.digest(), input_sha256(c.json()), handle,
            before.at(id), after.at(id)};
}

void append_intent_eco(const fs::path& directory, const IntentFix& fix, const GhostDiffPreview& preview) {
    if (preview.state() != GhostDiffPreview::State::Accepted || digest(preview) != fix.ghost_sha256 ||
        input_sha256(IntentContract::load(directory).json()) != fix.contract_sha256)
        throw std::invalid_argument("The accepted edit or the contract changed.");
    const auto path = directory / eco_filename;
    auto records = optional_file(path);
    string previous(64, '0');
    std::istringstream lines(records);
    constexpr std::string_view suffix = ",\"record_sha256\":\"";
    for (string line; std::getline(lines, line);) {
        detail::JsonValue row;
        string error;
        const auto pos = line.rfind(suffix);
        if (lines.eof() || pos == string::npos || !detail::StrictJsonParser(line).parse(row, error) ||
            row.obj_val.at("record_sha256").str_val != input_sha256(line.substr(0, pos) + "}") ||
            row.obj_val.at("previous_sha256").str_val != previous)
            throw std::invalid_argument("Invalid ECO hash chain.");
        previous = input_sha256(line);
    }
    const auto& p = fix.before.pill.value();
    const auto entry = "{\"previous_sha256\":\"" + previous + "\",\"requirement_id\":\"" + fix.id +
        "\",\"metric\":\"" + p.metric + "\",\"required\":\"" + p.limit +
        "\",\"before\":\"" + p.measured + "\",\"after\":\"" + fix.after.measured +
        "\",\"before_revision\":\"" + fix.before_revision + "\",\"after_revision\":\"" +
        fix.after_revision + "\",\"before_verification\":\"" + fix.before.verification_sha256 +
        "\",\"after_verification\":\"" + fix.after.verification_sha256 +
        "\",\"contract_sha256\":\"" + fix.contract_sha256 + "\",\"ghost_sha256\":\"" +
        fix.ghost_sha256 + "\"}";
    records += entry.substr(0, entry.size() - 1) + string(suffix) + input_sha256(entry) + "\"}\n";
    string error;
    if (!write_file_atomic(path, records, &error)) throw std::runtime_error(error);
}

} // namespace kr::ai_design
