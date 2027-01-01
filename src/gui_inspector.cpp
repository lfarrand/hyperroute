// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_inspector.hpp"

#include "kr/placement_io.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr {
namespace {
using Node = KiCadSExpr;
using Tool = GuiPcbTool;
using std::string;

void require(bool ok, const string& message) {
    if (!ok) throw std::invalid_argument(message);
}

// Convert the decimal digits to nanometres or millionths of a degree.
// Do not round a dimension to a different manufacturing size.
int quantity(std::string_view s, bool angle = false) {
    const bool negative = angle && s.starts_with('-');
    if (negative) s.remove_prefix(1);
    std::int64_t digits = 0, divisor = 1;
    bool point = false, digit = false;
    while (!s.empty()) {
        const char c = s.front();
        if (c == '.' && !point) {
            point = true;
            digit = false;
        } else if (c >= '0' && c <= '9') {
            require(digits < 100000000000LL && divisor < 1000000, "Too many digits.");
            digits = digits * 10 + (c - '0');
            if (point) divisor *= 10;
            digit = true;
        } else break;
        s.remove_prefix(1);
    }
    require(digit, "Enter a decimal number.");
    if (s.size() > 1 && s.starts_with(' ')) s.remove_prefix(1);
    if (angle) {
        require(s.empty() || s == "deg" || s == "degrees" || s == "°", "Use degrees.");
        require(digits <= 360 * divisor, "Use -360 to 360 degrees.");
        return static_cast<int>(digits * (negative ? -1000000 : 1000000) / divisor);
    }
    const int factor = s == "mm" ? 1000000 : s == "mil" ? 25400 : s == "um" ? 1000 : 0;
    require(factor != 0, "Use mm, mil or um.");
    const auto nm = digits * factor;
    require(nm > 0 && nm <= 100000000 * divisor && nm % divisor == 0,
            "Use 0.000001 to 100 mm in whole nanometres.");
    return static_cast<int>(nm / divisor);
}

string decimal(int n) {
    const auto magnitude = std::abs(static_cast<std::int64_t>(n));
    auto text = std::to_string(1000000 + magnitude % 1000000);
    text[0] = '.';
    while (text.back() == '0') text.pop_back();
    if (text.back() == '.') text.clear();
    return (n < 0 ? "-" : "") + std::to_string(magnitude / 1000000) + text;
}

bool graphic(const string& name) {
    return name == "gr_line" || name == "gr_arc" || name == "gr_rect" || name == "gr_poly" ||
           name == "gr_circle" || name == "gr_curve" || name == "gr_text" || name == "gr_text_box";
}

bool locked(const Node& node) {
    if (const auto* lock = node.find("locked")) return lock->size() == 1 || lock->atom_at(1) != "no";
    return std::ranges::any_of(node.items, [](const Node& n) { return !n.quoted && n.atom == "locked"; });
}

string json_string(const string& s) {
    string result = "\"";
    for (unsigned char c : s) {
        require(c >= 32, "Invalid character in a net or class name.");
        if (c == '"' || c == '\\') result += '\\';
        result += static_cast<char>(c);
    }
    return result + '"';
}

string set_classes(string project, const std::set<string>& nets, const string& name) {
    using Json = detail::JsonValue;
    Json root;
    string error;
    if (!detail::StrictJsonParser(project).parse(root, error)) throw std::invalid_argument(error);
    const auto& settings = root.obj_val.at("net_settings");
    const auto it = settings.obj_val.find("netclass_assignments");
    const auto* assignments = it == settings.obj_val.end() ? nullptr : &it->second;
    const bool create = !assignments || assignments->kind == Json::Kind::Null;
    require(create || assignments->kind == Json::Kind::Object, "Invalid net class assignments.");
    const auto value = "[" + json_string(name) + "]";
    string add;
    std::map<std::size_t, std::size_t, std::greater<>> changes;
    for (const auto& net : nets) {
        if (!create && assignments->obj_val.contains(net)) {
            const auto& old = assignments->obj_val.at(net);
            changes.emplace(old.byte_start, old.byte_end - old.byte_start);
        } else {
            if (!add.empty()) add += ",";
            add += json_string(net) + ":" + value;
        }
    }
    for (const auto& [start, size] : changes) project.replace(start, size, value);
    if (!assignments) project.insert(settings.byte_start + 1, "\"netclass_assignments\":{" + add + "},");
    else if (create) project.replace(assignments->byte_start, 4, "{" + add + "}");
    else if (!add.empty()) project.insert(assignments->byte_start + 1, add + (assignments->obj_val.empty() ? "" : ","));
    return project;
}
} // namespace

string GuiInspector::mm(int nm) { return decimal(nm) + " mm"; }

void GuiInspector::load() {
    const auto current = doc_.history_.at(doc_.cursor_).design;
    if (current == design_) return;
    auto board = read_kicad_pcb(current->board, UnknownBoardToken::Preserve);
    KiCadDesignRules rules;
    if (current->project) {
        try {
            rules = parse_kicad_project_rules(*current->project);
        } catch (const std::runtime_error&) {
            // Keep board fields available when the companion file has no usable rules.
            rules = {};
        }
    }
    pcb_ = std::move(board);
    rules_ = std::move(rules);
    objects_.clear();
    nets_.clear();
    footprints_.clear();
    for (std::size_t i = 0; i < pcb_.footprints.size(); ++i) {
        const auto& fp = pcb_.footprints[i];
        footprints_[fp.top_level_index] = i;
        objects_[fp.top_level_index] = "Footprint " + fp.reference;
    }
    const auto copper = [&](const auto& records) {
        for (const auto& r : records) {
            const auto id = r.top_level_index;
            objects_[id] = pcb_.root.items.at(id).head() + " " + r.net_name;
            if (!r.net_name.empty()) nets_[id] = r.net_name;
        }
    };
    copper(pcb_.segments);
    copper(pcb_.arcs);
    copper(pcb_.vias);
    copper(pcb_.zones);
    for (std::size_t i = 1; i < pcb_.root.size(); ++i) {
        const auto& n = pcb_.root.items[i];
        if (n.is_list && graphic(n.head()))
            objects_[i] = n.head() + (n.head() == "gr_text" && n.size() > 1 ? " " + n.items[1].atom : "");
    }
    design_ = current;
}

const std::map<std::size_t, string>& GuiInspector::objects() {
    load();
    return objects_;
}

std::optional<std::size_t> GuiInspector::record(const GuiPcb& view, const GuiPcbObject& obj) {
    const auto& b = view.board();
    switch (obj.kind) {
    case GuiPcbKind::Part:
    case GuiPcbKind::Pad: return b.footprints.at(obj.index).top_level_index;
    case GuiPcbKind::Zone: return b.zones.at(obj.index).top_level_index;
    case GuiPcbKind::Via: return b.vias.at(obj.index).top_level_index;
    case GuiPcbKind::Segment: return b.segments.at(obj.index).top_level_index;
    case GuiPcbKind::Arc: return b.arcs.at(obj.index).top_level_index;
    case GuiPcbKind::Edge: return {};
    }
    return {};
}

void GuiInspector::select(std::optional<std::size_t> id, bool extend) {
    if (id) require(objects().contains(*id), "Select an editable object.");
    auto& selection = doc_.selection_;
    if (!extend) selection.clear();
    if (id && !selection.insert(*id).second) selection.erase(*id);
}

void GuiInspector::add_record(std::size_t i) {
    const auto& n = pcb_.root.items.at(i);
    const auto put = [&](const string& field, const string& value) {
        auto& row = rows_[field];
        require(row.targets.insert(i).second, "Duplicate field " + field);
        if (row.targets.size() == 1) row.value = value;
        else if (row.value != value) {
            row.mixed = true;
            row.value = "<mixed>";
        }
    };
    put("Locked", locked(n) ? "yes" : "no");
    if (const auto* layer = n.find("layer")) put("Layer", layer->atom_at(1));
    if (footprints_.contains(i)) {
        put("Footprint", n.atom_at(1));
        for (auto* p : n.find_all("property")) {
            const auto& key = p->atom_at(1);
            put(key == "Reference" || key == "Value" ? key : "Field: " + key, p->atom_at(2));
        }
    }
    if (const auto* at = n.find("at"); at && (footprints_.contains(i) || n.head() == "gr_text")) {
        const double angle = at->size() > 3 ? at->number_at(3) : 0;
        require(std::isfinite(angle), "Invalid rotation.");
        const auto degrees = static_cast<int>(std::round(std::fmod(angle, 360.0) * 1e6));
        put("Rotation", decimal((degrees + 360000000) % 360000000) + " deg");
    }
    if (n.head() == "gr_text") put("Text", n.atom_at(1));
    const auto dimension = [&](const char* key, const char* field) {
        if (const auto* size = n.find(key)) {
            const auto nm = size->number_at(1) * 1e6;
            put(field, nm > 0 && nm <= 1e8 && std::abs(nm - std::round(nm)) < 1e-6
                ? mm(static_cast<int>(std::round(nm))) : size->atom_at(1) + " mm");
        }
    };
    if (n.head() == "segment" || n.head() == "arc") dimension("width", "Width");
    if (n.head() == "via") {
        dimension("size", "Diameter");
        dimension("drill", "Drill");
    }
    if (nets_.contains(i) && !rules_.net_classes.empty()) {
        string names;
        for (const auto& name : rules_.net_classes_for_net(nets_.at(i))) {
            if (!names.empty()) names += ", ";
            names += name;
        }
        put("Net class", names);
    }
}

const GuiInspector::Rows& GuiInspector::rows() {
    load();
    if (revision_ == doc_.revision() && selection_ == doc_.selection() && tool_ == doc_.tool()) return rows_;
    revision_ = 0;
    rows_.clear();
    for (auto i : doc_.selection()) add_record(i);
    const auto tool = doc_.tool();
    if (doc_.selection().empty() && tool != Tool::Select) {
        const auto& t = doc_.settings();
        const auto layers = pcb_.copper_layer_names();
        if (!layers.empty()) rows_["Layer"].value = t.layer.empty() ? layers.front() : t.layer;
        rows_["Grid"].value = mm(t.grid_nm);
        if (tool == Tool::Route || tool == Tool::Pair) {
            rows_["Width"].value = mm(t.width_nm);
            rows_["Angle"].value = t.angle;
            if (tool == Tool::Pair) rows_["Pair gap"].value = mm(t.gap_nm);
        }
        if (tool != Tool::Place) {
            rows_["Via structure"].value = t.via;
            rows_["Diameter"].value = mm(t.diameter_nm);
            rows_["Drill"].value = mm(t.drill_nm);
        }
    }
    revision_ = doc_.revision();
    selection_ = doc_.selection();
    tool_ = tool;
    return rows_;
}

GuiCommand GuiInspector::command(const string& field, const string& value, const GuiInspectorRow& row) const {
    GuiCommand cmd;
    cmd.base_revision = doc_.revision();
    std::vector<PlacementMove> moves;
    std::set<string> nets;
    for (const auto i : row.targets) {
        const auto& n = pcb_.root.items.at(i);
        require(field == "Locked" || !locked(n), "Unlock the selected objects first.");
        if (field == "Net class") {
            nets.insert(nets_.at(i));
            continue;
        }
        if (field == "Layer") {
            require(std::ranges::any_of(pcb_.layers, [&](const auto& l) {
                return l.canonical_name == value && (l.is_copper || graphic(n.head()));
            }), "Select a board layer that applies to all targets.");
        }
        if (footprints_.contains(i) && (field == "Rotation" || field == "Layer")) {
            const auto index = footprints_.at(i);
            const auto& fp = pcb_.footprints[index];
            const auto& layer = field == "Layer" ? value : fp.layer;
            require(layer == "F.Cu" || layer == "B.Cu", "Select F.Cu or B.Cu for a footprint.");
            const double angle = field == "Rotation" ? quantity(value, true) / 1e6 : fp.rotation_deg;
            moves.push_back({{}, {}, fp.position_um.x, fp.position_um.y, angle,
                             layer == "F.Cu" ? PlacementSide::Front : PlacementSide::Back, index});
            continue;
        }
        auto raw = pcb_.raw_text.substr(n.byte_start, n.byte_end - n.byte_start);
        const auto replace = [&](const Node& atom, const string& text) {
            raw.replace(atom.byte_start - n.byte_start, atom.byte_end - atom.byte_start, text);
        };
        if (field == "Locked") {
            require(value == "yes" || value == "no", "Use yes or no.");
            if (locked(n) == (value == "yes")) continue;
            if (auto* old = n.find("locked")) replace(*old, "(locked " + value + ")");
            else if (value == "no") {
                for (const auto& item : n.items)
                    if (!item.quoted && item.atom == "locked") { replace(item, ""); break; }
            } else raw.insert(raw.size() - 1, " (locked yes)");
        } else if (field == "Rotation") {
            const auto& at = *n.find("at");
            const string angle = decimal(quantity(value, true));
            if (at.size() > 3) replace(at.items[3], angle);
            else raw.insert(at.byte_end - n.byte_start - 1, " " + angle);
        } else if (field == "Width" || field == "Diameter" || field == "Drill") {
            const auto size = quantity(value);
            if (field != "Width") {
                const auto* other = n.find(field == "Diameter" ? "drill" : "size");
                require(other && !n.find("padstack"), "Use a simple via with a known drill.");
                const auto other_nm = other->number_at(1) * 1e6;
                require(field == "Diameter" ? size > other_nm : size < other_nm, "The drill must fit inside the via.");
            }
            const auto key = field == "Width" ? "width" : field == "Diameter" ? "size" : "drill";
            replace(n.find(key)->items.at(1), decimal(size));
        } else if (field == "Layer") {
            replace(n.find("layer")->items.at(1), quote_kicad_string(value));
        } else if (field == "Footprint" || field == "Text") {
            replace(n.items.at(1), quote_kicad_string(value));
        } else {
            if (field == "Reference") {
                require(row.targets.size() == 1 && std::ranges::none_of(pcb_.footprints, [&](const auto& fp) {
                    return fp.reference == value && fp.top_level_index != i;
                }), "Use a unique reference for one footprint.");
            }
            const auto key = field.starts_with("Field: ") ? field.substr(7) : field;
            for (const auto* p : n.find_all("property"))
                if (p->atom_at(1) == key) replace(p->items.at(2), quote_kicad_string(value));
        }
        cmd.edits.replace_top_level_raw.emplace_back(i, std::move(raw));
    }
    if (!moves.empty()) {
        const auto result = apply_placement_moves_to_pcb_text(pcb_.raw_text, moves);
        if (!result.ok) throw std::invalid_argument(result.errors.at(0));
        const auto updated = parse_kicad_sexpr(result.pcb_text);
        for (const auto& move : moves) {
            const auto i = pcb_.footprints.at(*move.footprint_index).top_level_index;
            const auto& n = updated.items.at(i);
            cmd.edits.replace_top_level_raw.emplace_back(i, result.pcb_text.substr(n.byte_start, n.byte_end - n.byte_start));
        }
    }
    if (!nets.empty()) {
        require(rules_.find_net_class(value), "Select a class from this project.");
        cmd.project = set_classes(*design_->project, nets, value);
        const auto updated = parse_kicad_project_rules(*cmd.project);
        for (const auto& net : nets)
            require(updated.net_classes_for_net(net) == std::vector<string>{value},
                    "A project pattern also sets the class for " + net);
    }
    return cmd;
}

void GuiInspector::edit(const string& field, const string& value) {
    require(!doc_.preview(), "Accept or cancel the preview first.");
    require(value != "<mixed>" && value.find_first_not_of(' ') != string::npos &&
            std::ranges::none_of(value, [](unsigned char c) { return c < 32 || c == 127; }),
            "Enter a value without control characters.");
    require(rows().contains(field), "This field is unavailable.");
    const auto& row = rows_.at(field);
    if (!row.mixed && row.value == value) return;
    if (selection_.empty()) {
        auto t = doc_.settings();
        if (field == "Layer") {
            const auto layers = pcb_.copper_layer_names();
            require(std::ranges::find(layers, value) != layers.end(), "Select a copper layer.");
            t.layer = value;
        } else if (field == "Angle") {
            require(value == "45" || value == "90" || value == "Free", "Use 45, 90 or Free.");
            t.angle = value;
        } else if (field == "Via structure") {
            require(value == "Through" || value == "Blind" || value == "Buried" || value == "Micro",
                    "Use Through, Blind, Buried or Micro.");
            t.via = value;
        } else {
            const int nm = quantity(value);
            if (field == "Grid") t.grid_nm = nm;
            if (field == "Width") t.width_nm = nm;
            if (field == "Pair gap") t.gap_nm = nm;
            if (field == "Diameter") t.diameter_nm = nm;
            if (field == "Drill") t.drill_nm = nm;
            require(t.drill_nm < t.diameter_nm, "The drill must fit inside the via.");
        }
        if (t != doc_.settings()) doc_.push({design_, std::move(t), true});
        return;
    }
    doc_.stage(command(field, value, row));
    try {
        const auto& next = *doc_.preview_;
        if (next.board != design_->board || next.project != design_->project) {
            doc_.check_source();
            doc_.push({doc_.preview_, doc_.settings(), true});
        }
        doc_.cancel();
    } catch (...) {
        doc_.cancel();
        throw;
    }
}

} // namespace kr
