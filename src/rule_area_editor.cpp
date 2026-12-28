// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rule_area_editor.hpp"

#include "dru_condition.hpp"
#include "file_set.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

template<class T>
bool has(const std::vector<T>& list, const T& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

constexpr std::array names{"Track", "Via", "Pad", "Zone", "Footprint"};
constexpr std::array types{DruItemType::Track, DruItemType::Via, DruItemType::Pad, DruItemType::Zone};
constexpr std::string_view marker = "\n# HyperRoute local areas 1\n";
constexpr std::string_view prefix = "# (scope ";

// KiCad stores coordinates in integer nanometres. Do not round a floor down.
void check_grid(double um) {
    require(std::isfinite(um) && std::abs(um) <= 2147483.647 &&
            std::abs(um * 1000 - std::round(um * 1000)) < 1e-6,
            "Use a value on the KiCad nanometre grid.");
}

std::string mm(double um) {
    check_grid(um);
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6) << um / 1000;
    return s.str();
}

void check_polygon(const std::vector<Vec2>& ring) {
    const auto n = ring.size();
    require(n >= 3, "An area needs three or more corners.");
    for (const auto& p : ring) {
        check_grid(p.x);
        check_grid(p.y);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = ring[i], b = ring[(i + 1) % n], c = ring[(i + 2) % n];
        require(norm(b - a) > kZeroGap, "Remove the repeated corner.");
        require(cross(b - a, c - b) != 0 || dot(b - a, c - b) > 0, "Two edges overlap.");
        for (auto j = i + 2; j < n; ++j) {
            if (i == 0 && j == n - 1) continue;
            require(!segments_intersect(a, b, ring[j], ring[(j + 1) % n]), "Two area edges intersect.");
        }
    }
}

void literal(const std::string& s) {
    require(!s.empty() && s.find_first_of("*?'\"\\[]") == std::string::npos &&
            std::none_of(s.begin(), s.end(), [](unsigned char ch) { return ch < 32; }),
            "Use a literal name without wildcards, quotes or control characters.");
}

std::string strings(const std::vector<std::string>& values) {
    std::string result;
    for (const auto& value : values) result += " " + quote_kicad_string(value);
    return result;
}

std::string zone(const LocalRuleArea& a) {
    std::string z = "(zone (name " + quote_kicad_string(a.name) + ") (layers" + strings(a.layers) +
                    ") (uuid " + quote_kicad_string(deterministic_zone_uuid(a.name, "local-rule-area")) +
                    ") (hatch edge 0.5) (keepout (tracks allowed) (vias allowed) (pads allowed)"
                    " (copperpour allowed) (footprints allowed))";
    if (!a.placement_group.empty())
        z += " (placement (enabled yes) (group " + quote_kicad_string(a.placement_group) + "))";
    z += " (polygon (pts";
    for (auto p : a.outline_um) z += " (xy " + mm(p.x) + " " + mm(p.y) + ")";
    return z + ")))";
}

// The comment keeps the selection and priority when several scalar rules share a zone.
// On input, compare the complete rule block with the rules for this selection.
std::string scope(const LocalRuleArea& a) {
    std::string line = std::string(prefix) + quote_kicad_string(a.name) + " " + std::to_string(a.priority) +
                       " " + quote_kicad_string(a.placement_group) + " " + mm(a.limits.clearance_um) +
                       " " + mm(a.limits.track_width_um) + " " + mm(a.limits.hole_clearance_um) + " (objects";
    for (auto object : a.objects) line += std::string(" ") + names.at(static_cast<std::size_t>(object));
    return line + ") (nets" + strings(a.nets) + ") (layers" + strings(a.layers) + "))\n";
}

LocalRuleArea read_scope(const KiCadSExpr& s) {
    LocalRuleArea a;
    a.name = s.atom_at(1);
    a.priority = std::stoi(s.atom_at(2));
    a.placement_group = s.atom_at(3);
    a.limits = {s.number_at(4) * 1000, s.number_at(5) * 1000, s.number_at(6) * 1000};
    const auto& objects = s.items.at(7);
    for (std::size_t i = 1; i < objects.size(); ++i) {
        const auto it = std::find(names.begin(), names.end(), objects.atom_at(i));
        require(it != names.end(), "Unknown area object.");
        a.objects.push_back(static_cast<AreaObject>(it - names.begin()));
    }
    for (std::size_t i = 1; i < s.items.at(8).size(); ++i) a.nets.push_back(s.items[8].atom_at(i));
    for (std::size_t i = 1; i < s.items.at(9).size(); ++i) a.layers.push_back(s.items[9].atom_at(i));
    return a;
}

std::string alternatives(const std::string& attr, const std::vector<std::string>& values) {
    std::string result;
    for (const auto& value : values) {
        if (!result.empty()) result += " || ";
        result += "A." + attr + " == '" + value + "'";
    }
    return "(" + result + ")";
}

struct Scalar {
    std::string kind;
    double AreaLimits::*value;
};
constexpr std::string_view rule_prefix = "HR426 ";

std::string rule_block(const std::vector<LocalRuleArea>& areas) {
    if (areas.empty()) return {};
    std::string block(marker);
    std::vector<std::tuple<double, int, std::string>> rules;
    for (const auto& a : areas) {
        block += scope(a);
        for (const Scalar& scalar : {Scalar{"clearance", &AreaLimits::clearance_um},
                                    Scalar{"track_width", &AreaLimits::track_width_um},
                                    Scalar{"hole_clearance", &AreaLimits::hole_clearance_um}}) {
            const double value = a.limits.*scalar.value;
            if (!value) continue;
            std::vector<std::string> objects;
            if (scalar.kind == "clearance") {
                for (auto o : a.objects) objects.emplace_back(names.at(static_cast<std::size_t>(o)));
            } else {
                objects.emplace_back("Track");
            }
            std::string when = "A.intersectsArea('" + a.name + "') && " + alternatives("Type", objects);
            if (!a.nets.empty()) when += " && " + alternatives("NetName", a.nets);
            for (const auto& layer : a.layers) {
                const auto title = std::string(rule_prefix) + a.name + " " + scalar.kind + " " + layer;
                rules.emplace_back(value, a.priority, "(rule " + quote_kicad_string(title) +
                    " (layer " + quote_kicad_string(layer) + ") (condition " + quote_kicad_string(when) +
                    ") (constraint " + scalar.kind + " (min " + mm(value) + "mm)))\n");
            }
        }
    }
    // Both readers use the last match. Put the largest minimum last for each constraint.
    std::sort(rules.begin(), rules.end());
    for (const auto& rule : rules) block += std::get<2>(rule);
    return block;
}

void decode(std::string& board, std::string& dru, std::vector<LocalRuleArea>& areas) {
    const auto pcb = read_kicad_pcb(board);
    const auto start = dru.find(marker);
    if (start == std::string::npos) return;
    std::istringstream input(dru.substr(start + marker.size()));
    std::map<std::size_t, std::size_t, std::greater<>> offsets;
    for (std::string line; std::getline(input, line) && line.starts_with(prefix);) {
        auto a = read_scope(parse_kicad_sexpr(line.substr(2)));
        auto it = std::find_if(pcb.zones.begin(), pcb.zones.end(), [&](const auto& z) { return z.name == a.name; });
        require(it != pcb.zones.end() && offsets.emplace(it->byte_start, it->byte_end).second, "Missing or duplicate area.");
        a.outline_um = it->outline_um;
        require(board.substr(it->byte_start, it->byte_end - it->byte_start) == zone(a),
                "The board and rule file disagree for " + a.name);
        areas.push_back(std::move(a));
    }
    require(dru.substr(start) == rule_block(areas), "The local rule block has changed.");
    dru.resize(start);
    for (auto [start_byte, end_byte] : offsets) board.erase(start_byte, end_byte - start_byte);
}

void check_limit(double value, double floor, const std::string& kind) {
    check_grid(value);
    require(value == 0 || (value > 0 && value >= floor), "The local " + kind + " is below the safety floor.");
}

void check_scope(const LocalRuleArea& a, const DruRuleEngine& engine, const KiCadPcb& pcb,
                 const KiCadDesignRules& project, const std::vector<DruRule>& existing) {
    literal(a.name);
    check_polygon(a.outline_um);
    auto check_names = [&](const KiCadSExpr& parent) {
        for (const auto* z : parent.find_all("zone")) {
            if (const auto* name = z->find("name"))
                require(!glob_match(a.name, name->atom_at(1)), "A zone already has this name.");
        }
    };
    check_names(pcb.root);
    for (const auto* fp : pcb.root.find_all("footprint")) check_names(*fp);
    require(!a.layers.empty() && !a.objects.empty(), "Select copper layers and objects.");
    auto unique = []<class T>(const std::vector<T>& v) { return std::set<T>(v.begin(), v.end()).size() == v.size(); };
    require(unique(a.layers) && unique(a.nets) && unique(a.objects), "Remove the duplicate selection.");
    for (const auto& layer : a.layers) {
        const int index = engine.layer_index(layer);
        for (const auto& other : pcb.layers)
            require(other.canonical_name == layer || other.user_name != layer, "Ambiguous layer alias " + layer);
        require(index >= 0 && engine.layer_name(index) == layer &&
                dru_layer_mask(layer, pcb.copper_layer_names()) == (std::uint64_t{1} << index),
                "Unknown or ambiguous copper layer " + layer);
    }
    for (const auto& net : a.nets) {
        literal(net);
        const int index = engine.net_index(net);
        require(index >= 0, "Unknown net " + net);
        for (int i = 0; i < engine.num_nets(); ++i)
            require(i == index || !glob_match(net, engine.net_name(i)), "Ambiguous net name " + net);
    }
    const auto& l = a.limits;
    if (has(a.objects, AreaObject::Footprint)) {
        literal(a.placement_group);
        require(a.objects.size() == 1 && a.nets.empty() && !l.clearance_um && !l.track_width_um &&
                !l.hole_clearance_um, "Keep placement groups separate from copper restrictions.");
        return;
    }
    require(a.placement_group.empty(), "Select footprints for a placement group.");
    require(l.clearance_um || (a.objects.size() == 1 && (l.track_width_um || l.hole_clearance_um)),
            "Select a limit for each object.");
    require(has(a.objects, AreaObject::Track) || (!l.track_width_um && !l.hole_clearance_um),
            "Track width and track-to-hole clearance need tracks.");

    const auto& board = project.board_rules;
    AreaLimits floor{board.min_clearance_um.value_or(0), board.min_track_width_um.value_or(0),
                     board.min_hole_clearance_um.value_or(0)};
    // A custom rule can replace a class or layer minimum. Protect both sides of a copper pair.
    for (const auto& nc : project.net_classes)
        floor.clearance_um = std::max(floor.clearance_um, nc.clearance_um.value_or(0));
    for (const auto& layer : project.layer_constraints) {
        floor.clearance_um = std::max(floor.clearance_um, layer.min_clearance_um.value_or(0));
        floor.track_width_um = std::max(floor.track_width_um, layer.min_width_um.value_or(0));
        require(!l.track_width_um || !layer.max_width_um || l.track_width_um <= *layer.max_width_um,
                "The local width exceeds a layer maximum.");
    }
    // Do not hide a stronger project rule. An arbitrary condition can match part of an area.
    for (const auto& r : existing) {
        for (const auto& c : r.constraints) {
            double value = 0;
            if (c.kind == "clearance") value = l.clearance_um;
            if (c.kind == "track_width") value = l.track_width_um;
            if (c.kind == "hole_clearance") value = l.hole_clearance_um;
            if (!value) continue;
            require(r.priority <= 0 && value >= c.min_um.value_or(0) && (!c.max_um || value <= *c.max_um),
                    "The local limit conflicts with project rule " + r.name);
        }
    }
    check_limit(l.clearance_um, floor.clearance_um, "clearance");
    check_limit(l.track_width_um, floor.track_width_um, "track width");
    check_limit(l.hole_clearance_um, floor.hole_clearance_um, "hole clearance");
}

DruRuleEngine compile_rules(const KiCadPcb& pcb, const KiCadDesignRules& project, const std::string& dru) {
    DruEngineConfig config;
    config.raw_dru_text = dru;
    auto engine = DruRuleEngine::compile(pcb, project, config);
    if (!engine.ok()) throw std::invalid_argument(engine.errors().front());
    if (!engine.warnings().empty()) throw std::invalid_argument(engine.warnings().front());
    return engine;
}

}  // namespace

std::vector<Vec2> LocalRuleArea::box(Vec2 start, Vec2 end) {
    return {start, {end.x, start.y}, end, {start.x, end.y}};
}

AreaPosition LocalRuleArea::position(Vec2 point) const {
    if (dist_point_polyline_closed(point, outline_um) <= kZeroGap) return AreaPosition::OnBoundary;
    return point_in_polygon(point, outline_um) ? AreaPosition::Inside : AreaPosition::Outside;
}

struct RuleAreaEditor::Candidate {
    std::string board, rules;
    DruRuleEngine engine;
};

RuleAreaEditor::RuleAreaEditor(const std::filesystem::path& board, AreaLimits process)
    : path_(std::filesystem::absolute(board)), process_(process) {
    require(path_.extension() == ".kicad_pcb", "Select a KiCad board.");
    auto path = path_;
    auto source = detail::FileUpdate(path);
    require(source.original.has_value(), "Cannot find the board.");
    board_ = std::move(*source.original);
    rules_ = detail::FileUpdate(path.replace_extension(".kicad_dru")).original;
    project_ = detail::FileUpdate(path.replace_extension(".kicad_pro")).original;
    base_board_ = board_;
    base_rules_ = rules_.value_or("");
    decode(base_board_, base_rules_, areas);
    if (base_rules_.find_first_not_of(" \t\n\r") == std::string::npos) base_rules_ = "(version 1)\n";
    prepare();
}

RuleAreaEditor::Candidate RuleAreaEditor::prepare() const {
    auto project = project_ ? parse_kicad_project_rules(*project_) : KiCadDesignRules{};
    auto protect = [](std::optional<double>& minimum, double process) {
        require(std::isfinite(process) && process >= 0, "Invalid process floor.");
        if (process > minimum.value_or(0)) minimum = process;
    };
    protect(project.board_rules.min_clearance_um, process_.clearance_um);
    protect(project.board_rules.min_track_width_um, process_.track_width_um);
    auto& hole = project.board_rules.min_hole_clearance_um;
    if (hole.value_or(0) == 0) hole = project.board_rules.min_clearance_um;
    protect(hole, process_.hole_clearance_um);
    const auto original = read_kicad_pcb(base_board_);
    const auto forms = parse_kicad_sexpr_list(base_rules_);
    require(!forms.empty() && forms.front().head() == "version" && forms.front().atom_at(1) == "1",
            "Use a version 1 KiCad rule file.");
    for (std::size_t i = 1; i < forms.size(); ++i) {
        const auto& form = forms[i];
        const auto conditions = form.find_all("condition");
        require(form.head() == "rule" && (conditions.empty() ||
                (conditions.size() == 1 && conditions.front()->size() == 2 &&
                 conditions.front()->items[1].quoted)), "Unsupported project rule or condition.");
    }
    const auto base = compile_rules(original, project, base_rules_);
    const auto existing = parse_dru_rules(base_rules_);
    require(existing.size() == forms.size() - 1, "Cannot verify all project rules.");
    for (const auto& r : existing) {
        require(!r.name.starts_with(rule_prefix), "The local rule file has no matching scope.");
        require(r.severity != "ignore" || r.condition.empty(), "Cannot verify an ignored condition in " + r.name);
        // A new zone must not activate a project rule that selects areas by name or wildcard.
        const auto tokens = tokenize_condition(r.condition);
        for (std::size_t i = 0; i + 2 < tokens.size(); ++i) {
            if (tokens[i].kind != DruToken::Kind::Ident || !glob_match("*area", tokens[i].text) ||
                tokens[i + 1].kind != DruToken::Kind::LParen) continue;
            for (const auto& a : areas)
                require(tokens[i + 2].kind == DruToken::Kind::String && !glob_match(tokens[i + 2].text, a.name),
                        "The area could change project rule " + r.name);
        }
    }
    std::vector<std::string> used;
    std::string zones;
    for (const auto& a : areas) {
        for (const auto& name : used) require(!glob_match(name, a.name), "Duplicate local area name.");
        used.push_back(a.name);
        check_scope(a, base, original, project, existing);
        zones += zone(a);
    }
    auto board = base_board_;
    board.insert(original.root.byte_end - 1, zones);
    auto rules = base_rules_ + rule_block(areas);
    auto engine = compile_rules(read_kicad_pcb(board), project, rules);
    return {std::move(board), std::move(rules), std::move(engine)};
}

AreaInspection RuleAreaEditor::inspect(Vec2 point, const std::string& layer, AreaObject object,
                                       const std::string& net) const {
    require(std::isfinite(point.x) && std::isfinite(point.y), "Invalid inspection point.");
    auto candidate = prepare();
    const auto& engine = candidate.engine;
    const int li = engine.layer_index(layer);
    require(li >= 0, "Unknown copper layer.");
    AreaInspection result;
    for (const auto& a : areas) {
        if (!has(a.layers, layer) || !has(a.objects, object)) continue;
        if (object == AreaObject::Footprint ? a.placement_group != net : !a.nets.empty() && !has(a.nets, net))
            continue;
        result.areas.push_back({a.name, a.position(point)});
    }
    if (object == AreaObject::Footprint) return result;
    const int ni = engine.net_index(net);
    require(net.empty() || ni >= 0, "Unknown inspection net.");
    ClearanceQuery q;
    q.layer_idx = li;
    q.net_a = ni;
    q.type_a = types.at(static_cast<std::size_t>(object));
    q.single_net = true;
    q.point_um = point;
    result.clearance = engine.query_clearance(q);
    if (object == AreaObject::Track) {
        result.track_width = engine.query_track_width({ni, li, DruItemType::Track, point, std::nullopt});
        result.hole_clearance = engine.query_hole_clearance(ni, li, point);
    }
    return result;
}

void RuleAreaEditor::save() {
    auto next = prepare();
    auto board = next.board, rules = next.rules;
    std::vector<LocalRuleArea> restored;
    decode(board, rules, restored);
    require(board == base_board_ && rules == base_rules_ && restored.size() == areas.size(),
            "Cannot restore the local areas.");
    auto path = path_;
    std::array updates{detail::FileUpdate(path_), detail::FileUpdate(path.replace_extension(".kicad_dru"))};
    require(updates[0].original == board_ && updates[1].original == rules_ &&
            detail::FileUpdate(path.replace_extension(".kicad_pro")).original == project_,
            "The board or project has changed. Open the board again.");
    updates[0].candidate = &next.board;
    updates[1].candidate = &next.rules;
    detail::publish_files(updates, {});
    board_ = std::move(next.board);
    rules_ = std::move(next.rules);
}

}  // namespace kr
