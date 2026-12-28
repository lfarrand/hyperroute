// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-room Specctra DSN reader. Implements the observed file format written by
// KiCad's Specctra exporter (see docs/research/specctra-notes); no KiCad code is used.
#include "kr/dsn_reader.hpp"
#include "kr/board_input.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

#include "kr/sexpr.hpp"

namespace kr {

namespace {

struct PadstackShape {
    std::string layer;  // layer name, or "signal"/"power" for all
    Shape shape;
};
struct Padstack {
    std::string name;
    int line = 0;
    std::vector<PadstackShape> shapes;
};
struct ImagePin {
    std::string padstack;
    std::string id;
    double rot = 0;
    Vec2 pos;
};
struct ImageKeepout {
    Keepout::Kind kind;
    std::string layer;
    Shape shape;
    double clearance = -1.0;
    std::string allowed_net;
    std::string name;
    double via_clearance = -1.0;
    bool claimable = false;
};
struct Image {
    std::vector<ImagePin> pins;
    std::vector<ImageKeepout> keepouts;
};

bool decode_hex_utf8(std::string_view hex, std::string& out) {
    if (hex.empty() || (hex.size() & 1u) != 0) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.clear();
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

// Parse a graphic keepout id emitted by tools/kicad_roundtrip.py:
//   "kr_graphic|copper|<scope>|<layer>"
//   "kr_graphic|mask|<scope>|<layer>[|net=<hex>|claim]"
// <scope> is "board" or a footprint reference. "claim" marks a mask aperture that exposed no
// net before routing (Keepout::claimable). Leaves kind unchanged for ordinary ids.
void parse_graphic_keepout_id(const std::string& id, Keepout::Kind& kind, std::string& label,
                              std::string& allowed_net, bool& claimable) {
    static constexpr std::string_view kPrefix = "kr_graphic|";
    if (id.size() <= kPrefix.size() || id.compare(0, kPrefix.size(), kPrefix) != 0) {
        label = id;
        return;
    }
    std::vector<std::string> parts;
    std::size_t pos = kPrefix.size();
    while (pos <= id.size()) {
        std::size_t bar = id.find('|', pos);
        if (bar == std::string::npos) {
            parts.push_back(id.substr(pos));
            break;
        }
        parts.push_back(id.substr(pos, bar - pos));
        pos = bar + 1;
    }
    if (parts.size() < 3) {
        label = id;
        return;
    }
    const std::string& gkind = parts[0];
    const std::string& scope = parts[1];
    const std::string& layer = parts[2];
    if (gkind != "copper" && gkind != "mask") {
        label = id;
        return;
    }
    if (gkind == "mask") kind = Keepout::Kind::Mask;
    const std::string where = (scope.empty() || scope == "board") ? "board" : ("footprint " + scope);
    label = where + " " + layer + " " + gkind + " graphic";
    for (std::size_t i = 3; i < parts.size(); ++i) {
        if (parts[i].size() > 4 && parts[i].compare(0, 4, "net=") == 0) {
            std::string decoded;
            if (decode_hex_utf8(std::string_view(parts[i]).substr(4), decoded)) allowed_net = std::move(decoded);
        } else if (parts[i] == "claim" && gkind == "mask") {
            claimable = true;
        }
    }
    // An aperture that exposes a net is that net's, never open to a claim.
    if (!allowed_net.empty()) claimable = false;
}

class DsnReader {
public:
    explicit DsnReader(const SNode& root) : root_(root) {
        auto& facts = board_.input.emplace();
        for (auto fact : {InputFact::Layers, InputFact::Geometry, InputFact::Spans,
                          InputFact::Locks, InputFact::Fills})
            facts.states[fact] = InputState::Supplied;
        facts.states[InputFact::Materials] = InputState::Absent;
    }

    Board read(bool inspect_unknown_units) {
        if (root_.head() != "pcb" && root_.head() != "PCB")
            throw ParseError("not a Specctra design: expected (pcb ...), found (" + root_.head() + " ...)", root_.line);
        if (root_.size() > 1 && !root_.items[1].is_list) board_.name = root_.items[1].atom;
        // Inspection can keep the syntax tree without inventing a coordinate conversion.
        if (inspect_unknown_units) {
            for (const char* key : {"resolution", "unit"}) {
                const auto* node = root_.find(key);
                if (node && !unit_to_um(node->atom_at(1))) {
                    board_.input->unit = node->atom_at(1);
                    board_.input->states.clear();
                    board_.input->states[InputFact::Units] = InputState::Unknown;
                    return std::move(board_);
                }
            }
        }
        read_units();
        for (const char* key : {"unit", "resolution", "structure", "library", "placement", "network", "wiring"})
            if (root_.find_all(key).size() > 1)
                loss(InputFact::Geometry, key, "Duplicate input section");
        const SNode* structure = root_.find("structure");
        if (!structure) throw ParseError("missing (structure ...) section", root_.line);
        read_layers(*structure);
        if (board_.layers.empty()) throw ParseError("no copper layers in (structure ...)", structure->line);
        read_boundary(*structure);
        auto& facts = *board_.input;
        facts.states[InputFact::Outline] = board_.boundaries.empty() ? InputState::Absent : InputState::Supplied;
        facts.states[InputFact::Nets] = root_.find("network") ? InputState::Supplied : InputState::Absent;
        facts.states[InputFact::Rules] = structure->find("rule") ? InputState::Supplied : InputState::Defaulted;
        if (structure->find_all("rule").size() > 1 || structure->find("layer_rule") || root_.find("rule"))
            loss(InputFact::Rules, "structure", "Unsupported rule scope or precedence");
        read_rules(structure->find("rule"), board_.default_width, board_.default_clearance);
        if (const SNode* lib = root_.find("library")) read_library(*lib);
        read_structure_keepouts(*structure);
        read_vias(*structure);
        if (const SNode* pl = root_.find("placement")) read_placement(*pl);
        if (const SNode* nw = root_.find("network")) read_network(*nw);
        resolve_keepout_nets();
        if (const SNode* wiring = root_.find("wiring")) read_wiring(*wiring);
        if (const SNode* parser = root_.find("parser")) read_pad_clearances(*parser);
        read_planes(*structure);  // needs the nets
        if (!board_.planes.empty()) facts.states[InputFact::Fills] = InputState::Unknown;
        return std::move(board_);
    }

private:
    const SNode& root_;
    Board board_;
    InputBudget budget_;
    void loss(InputFact fact, const std::string& object, const std::string& message,
              InputState state = InputState::Unsupported) {
        board_.input->issues.push_back({fact, state, object, message});
    }

    double scale_ = 1.0;  // DSN coordinate unit -> um
    std::map<std::string, Padstack> padstacks_;
    std::map<std::string, Image> images_;
    std::vector<std::string> structure_vias_;
    std::map<std::string, std::size_t> ref_first_pad_;  // ref -> first pad index
    std::vector<std::pair<std::size_t, std::string>> keepout_allowed_nets_;

    static Vec2 checked(Vec2 p, int line) {
        if (!valid_length_um(std::abs(p.x)) || !valid_length_um(std::abs(p.y)))
            throw ParseError("input.geometry: coordinate out of range", line);
        return p;
    }

    double num(const SNode& n, std::size_t i) const { return checked({n.number_at(i) * scale_, 0}, n.line).x; }

    // KiCad stores each physical length in a signed 32-bit count of nanometres, so no real
    // board has a width, clearance or diameter beyond this. A larger one (the fuzz input
    // fuzz/regressions/huge-class-width.dsn has a width of 4e46 um) is rejected here: the
    // router turns these lengths into grid cells, and casting such a count to int is undefined.
    double length(const SNode& n, std::size_t i) const {
        const double v = n.number_at(i) * scale_;
        if (!valid_length_um(v))
            throw ParseError("'" + n.head() + "' length " + n.atom_at(i) + " is out of range", n.line);
        return v;
    }

    void read_units() {
        if (const SNode* r = root_.find("resolution")) {
            board_.resolution_unit = r->atom_at(1);
            board_.resolution_value = r->number_at(2);
            if (unit_to_um(board_.resolution_unit) == 0)
                throw ParseError("unknown resolution unit '" + board_.resolution_unit + "'", r->line);
            if (board_.resolution_value <= 0) throw ParseError("resolution must be positive", r->line);
        }
        std::string unit = board_.resolution_unit;
        if (const SNode* u = root_.find("unit")) unit = u->atom_at(1);
        auto& facts = *board_.input;
        facts.states[InputFact::Units] = root_.find("unit") || root_.find("resolution")
            ? InputState::Supplied : InputState::Defaulted;
        facts.unit = unit;
        facts.precision_um = 1.0 / board_.units_per_um();
        if (!(facts.precision_um > 0) || !std::isfinite(facts.precision_um))
            throw ParseError("input.units: invalid precision", root_.line);
        scale_ = unit_to_um(unit);
        if (scale_ == 0) throw ParseError("unknown unit '" + unit + "'", root_.line);
    }

    void read_layers(const SNode& s) {
        std::set<std::string> names;
        for (const SNode* l : s.find_all("layer")) {
            Layer layer;
            layer.name = l->atom_at(1);
            if (const SNode* t = l->find("type")) layer.power = t->atom_at(1) == "power";
            if (layer.name.empty() || !names.insert(layer.name).second)
                loss(InputFact::Layers, layer.name, "Ambiguous copper layer");
            if (l->find("rule")) loss(InputFact::Rules, layer.name, "Unsupported layer rule");
            board_.layers.push_back(layer);
        }
    }

    std::vector<Vec2> coords(const SNode& n, std::size_t first) const {
        std::vector<Vec2> pts;
        std::size_t i = first;
        for (; i + 1 < n.size() && !n.items[i].is_list && !n.items[i + 1].is_list; i += 2) {
            double x = 0, y = 0;
            if (!parse_number(n.items[i].atom, x) || !parse_number(n.items[i + 1].atom, y)) break;
            pts.push_back(checked({x * scale_, y * scale_}, n.line));
        }
        if (i < n.size() && !n.items[i].is_list)
            throw ParseError("input.geometry: incomplete coordinate pair", n.line);
        return pts;
    }

    // KiCad's custom padstack is a convex hull. The bridge supplies the effective
    // polygon in board coordinates, so do not rotate or mirror it a second time.
    void read_pad_outline(const SNode& entry) {
        const auto data = parse_sexpr(entry.atom_at(2));
        std::string ref, pin;
        if (data.size() != 5 || !decode_hex_utf8(data.atom_at(0), ref) || !decode_hex_utf8(data.atom_at(1), pin))
            throw ParseError("invalid custom pad identity", entry.line);
        const Vec2 pos{num(data, 2), num(data, 3)};
        const auto& poly = data.items[4];
        if (poly.head() != "polygon" || poly.size() < 9 || poly.size() % 2 == 0 || poly.number_at(2) != 0)
            throw ParseError("invalid custom pad outline", entry.line);
        const double ordinal = poly.number_at(1);
        if (!(ordinal >= 0 && ordinal < board_.layers.size() && ordinal == static_cast<int>(ordinal)))
            throw ParseError("invalid custom pad layer", entry.line);
        const int layer = static_cast<int>(ordinal);
        // KiCad suffixes repeated pin numbers with @N. Resolve the physical pad
        // by its origin as well, allowing for DSN coordinate rounding.
        LayerShape* target = nullptr;
        int net = -1;
        for (auto match : pads_of(ref, pin)) {
            auto& pad = board_.pads[match.pad];
            if (norm(pad.pos - pos) > 1.0) continue;
            for (auto& cs : pad.copper) {
                if (cs.layer != layer) continue;
                if (target) throw ParseError("ambiguous custom pad " + ref + "-" + pin, entry.line);
                target = &cs;
                net = pad.net;
            }
        }
        if (!target) throw ParseError("missing custom pad " + ref + "-" + pin, entry.line);
        auto pts = coords(poly, 3);
        if (pts.size() != (poly.size() - 3) / 2) throw ParseError("invalid custom pad vertices", entry.line);
        // Keep the conservative DSN land for foreign clearance only. KiCad's
        // effective polygon can inscribe curved edges. It alone decides contact.
        board_.pad_clearances.push_back({entry.atom_at(1), net, 0, {std::move(*target)}, {}});
        target->shape = Shape::polygon(std::move(pts));
    }

    // The KiCad bridge writes optional standard parser constants. Use placed native
    // shapes, never a pin number as a physical-pad key (duplicate and empty numbers exist).
    void read_pad_clearances(const SNode& parser) {
        constexpr std::string_view prefix = "HR_PAD_V1_";
        for (const SNode* entry : parser.find_all("constant")) {
            if (entry->size() >= 2 && entry->atom_at(1).starts_with("HR_OUTLINE_V1_")) {
                read_pad_outline(*entry);
                continue;
            }
            if (entry->size() < 2 || !entry->atom_at(1).starts_with(prefix)) continue;
            PadClearance pad;
            pad.uuid = entry->atom_at(1).substr(prefix.size());
            const auto data = parse_sexpr(entry->atom_at(2));
            pad.floor = num(data, 0);
            if (pad.uuid.empty() || data.size() < 3 || !(pad.floor > 0 && pad.floor <= kMaxLengthUm))
                throw ParseError("invalid local pad clearance", entry->line);
            const auto& hex = data.atom_at(1);
            if (hex != "-") {
                constexpr std::string_view digits = "0123456789abcdef";
                std::string net_name;
                if (hex.empty() || hex.size() % 2) throw ParseError("invalid pad net encoding", entry->line);
                for (std::size_t i = 0; i < hex.size(); i += 2) {
                    auto hi = digits.find(hex[i]), lo = digits.find(hex[i + 1]);
                    if (hi == digits.npos || lo == digits.npos) throw ParseError("invalid pad net encoding", entry->line);
                    net_name += static_cast<char>(hi * 16 + lo);
                }
                pad.net = board_.net_index(net_name);
                if (pad.net < 0) throw ParseError("local pad clearance names unknown net " + net_name, entry->line);
            }
            for (std::size_t i = 2; i < data.size(); ++i) {
                const auto& item = data.items[i];
                bool hole = item.head() == "path" && item.atom_at(1) == "hole" && item.size() == 7;
                bool circle = item.head() == "circle" && item.size() == 5;
                bool poly = item.head() == "polygon" && item.size() >= 9 && item.size() % 2 == 1;
                if (!(hole || circle || poly)) throw ParseError("invalid local pad shape", entry->line);
                // read_shape also accepts partial paths in standard DSNs. Require a complete
                // numeric record here: dropping a coordinate could silently shrink a floor.
                for (std::size_t j = 2; j < item.size(); ++j) item.number_at(j);
                if (poly ? item.number_at(2) != 0 : item.number_at(2) <= 0)
                    throw ParseError("invalid local pad aperture", entry->line);
                std::string layer;
                std::vector<Shape> shapes;
                if (!read_shape(item, layer, shapes) || shapes.size() != 1)
                    throw ParseError("invalid local pad geometry", entry->line);
                if (hole) {
                    pad.holes.push_back(std::move(shapes.front()));
                } else {
                    double ordinal = item.number_at(1);
                    if (!(ordinal >= 0 && ordinal < board_.layers.size() && ordinal == static_cast<int>(ordinal)))
                        throw ParseError("invalid local pad copper layer", entry->line);
                    pad.copper.push_back({static_cast<int>(ordinal), std::move(shapes.front())});
                }
            }
            board_.pad_clearances.push_back(std::move(pad));
        }
    }

    void read_boundary(const SNode& s) {
        for (const SNode* b : s.find_all("boundary")) {
            for (const auto& item : b->items) {
                if (!item.is_list) continue;
                if (item.head() == "path" || item.head() == "polygon") {
                    auto pts = coords(item, 3);
                    if (pts.size() >= 2 && pts.front().x == pts.back().x && pts.front().y == pts.back().y) pts.pop_back();
                    if (pts.size() >= 3) board_.boundaries.push_back(std::move(pts));
                    else loss(InputFact::Outline, item.head(), "Incomplete outline");
                } else if (item.head() == "rect") {
                    Shape r = Shape::rect(num(item, 2), num(item, 3), num(item, 4), num(item, 5));
                    board_.boundaries.push_back(r.pts);
                } else {
                    loss(InputFact::Outline, item.head(), "Unsupported outline shape");
                }
            }
        }
        if (board_.boundaries.empty()) board_.warnings.push_back("no board boundary; routing area is unbounded by outline");
    }

    void read_rules(const SNode* rule, double& width, double& clearance, bool mask = false) {
        if (!rule) return;
        for (const auto& item : rule->items) {
            if (!item.is_list) continue;
            if (item.head() == "width" && item.size() == 2) continue;
            if (item.head() == "clearance" &&
                (item.size() == 2 || (item.size() == 3 && item.find("type") && item.find("type")->size() == 2)))
                continue;
            loss(InputFact::Rules, item.head(), "Unsupported constraint or qualifier");
        }
        if (rule->find_all("width").size() > 1)
            loss(InputFact::Rules, "width", "Ambiguous width precedence");
        if (const SNode* w = rule->find("width")) width = length(*w, 1);
        bool seen_clearance = false;
        double max_default_smd = -1.0;
        for (const SNode* c : rule->find_all("clearance")) {
            const double value = length(*c, 1);
            if (const auto* type = c->find("type")) {
                const auto& name = type->atom_at(1);
                if (name == "default_smd") {
                    max_default_smd = std::max(max_default_smd, value);
                } else if (name != "smd_smd" && name != "pad_pad" && name != "smd_pad" &&
                           name != "pad_smd" && !(mask && name == "via_via")) {
                    loss(InputFact::Rules, name, "Unsupported typed clearance");
                }
                continue;
            }
            if (seen_clearance) loss(InputFact::Rules, "clearance", "Ambiguous clearance precedence");
            seen_clearance = true;
            clearance = value;
        }
        if (max_default_smd >= 0.0 && max_default_smd > clearance)
            loss(InputFact::Rules, "default_smd", "Unsupported typed clearance");
    }

    // Parse a shape descriptor such as (circle L d [x y]), (rect L x0 y0 x1 y1),
    // (polygon L aperture x y ...), (path L width x y ...). Returns false if unsupported.
    bool read_shape(const SNode& n, std::string& layer, std::vector<Shape>& out) {
        const std::string& kind = n.head();
        if (kind == "circle") {
            layer = n.atom_at(1);
            double d = length(n, 2);
            Vec2 c;
            if (n.size() == 4) loss(InputFact::Geometry, layer, "Incomplete circle centre");
            if (n.size() >= 5) c = {num(n, 3), num(n, 4)};
            out.push_back(Shape::circle(c, d / 2));
            return true;
        }
        if (kind == "rect") {
            layer = n.atom_at(1);
            out.push_back(Shape::rect(num(n, 2), num(n, 3), num(n, 4), num(n, 5)));
            return true;
        }
        if (kind == "polygon") {
            layer = n.atom_at(1);
            double aperture = length(n, 2);
            auto pts = coords(n, 3);
            if (pts.size() >= 2 && pts.front().x == pts.back().x && pts.front().y == pts.back().y) pts.pop_back();
            if (pts.size() < 3) return false;
            if (aperture > 0) budget_.expand(pts.size(), 1);
            if (aperture > 0)
                for (std::size_t i = 0; i < pts.size(); ++i)
                    out.push_back(Shape::capsule(pts[i], pts[(i + 1) % pts.size()], aperture / 2));
            out.push_back(Shape::polygon(std::move(pts)));
            return true;
        }
        if (kind == "path") {
            layer = n.atom_at(1);
            double w = length(n, 2);
            auto pts = coords(n, 3);
            if (pts.empty()) return false;
            if (pts.size() == 1) pts.push_back(pts[0]);
            budget_.expand(pts.size() - 1, 1);
            for (std::size_t i = 0; i + 1 < pts.size(); ++i) out.push_back(Shape::capsule(pts[i], pts[i + 1], w / 2));
            return true;
        }
        return false;
    }

    // Resolve a keepout or keepout-window layer name to concrete copper layer indices per
    // Specctra's reserved layer names: "pcb" = all layers, "signal" = signal-type layers,
    // "power" = power-type layers, otherwise a single named layer (`known = false` if absent).
    std::vector<int> resolve_layer_set(const std::string& name, bool& known) const {
        known = true;
        std::vector<int> out;
        if (name == "pcb") {
            for (int i = 0; i < static_cast<int>(board_.layers.size()); ++i) out.push_back(i);
            return out;
        }
        if (name == "signal") {
            for (int i = 0; i < static_cast<int>(board_.layers.size()); ++i)
                if (!board_.layers[static_cast<std::size_t>(i)].power) out.push_back(i);
            return out;
        }
        if (name == "power") {
            for (int i = 0; i < static_cast<int>(board_.layers.size()); ++i)
                if (board_.layers[static_cast<std::size_t>(i)].power) out.push_back(i);
            return out;
        }
        const int idx = board_.layer_index(name);
        if (idx < 0) {
            known = false;
            return out;
        }
        out.push_back(idx);
        return out;
    }

    // Layer name -> list of layer indices (empty if unknown). "signal"/"power"/"pcb" mean all
    // for pads, vias and solid keepouts.
    std::vector<int> resolve_layers(const std::string& name) const {
        if (name == "signal" || name == "power" || name == "pcb") return {-1};
        int idx = board_.layer_index(name);
        if (idx < 0) return {};
        return {idx};
    }

    void read_library(const SNode& lib) {
        for (const SNode* ps : lib.find_all("padstack")) {
            Padstack p;
            p.name = ps->atom_at(1);
            p.line = ps->line;
            for (const SNode* sh : ps->find_all("shape")) {
                for (const auto& item : sh->items) {
                    if (!item.is_list) continue;
                    std::string layer;
                    std::vector<Shape> shapes;
                    if (!read_shape(item, layer, shapes)) {
                        loss(InputFact::Geometry, p.name, "Unsupported padstack shape " + item.head());
                        board_.warnings.push_back("padstack " + p.name + ": unsupported shape '" + item.head() + "' ignored");
                        continue;
                    }
                    for (auto& s : shapes) p.shapes.push_back({layer, std::move(s)});
                }
            }
            if (padstacks_.contains(p.name)) loss(InputFact::Geometry, p.name, "Duplicate padstack");
            padstacks_[p.name] = std::move(p);
        }
        for (const SNode* im : lib.find_all("image")) {
            Image img;
            for (const SNode* pin : im->find_all("pin")) {
                ImagePin ip;
                std::vector<std::string> atoms;
                for (std::size_t i = 1; i < pin->size(); ++i) {
                    const SNode& it = pin->items[i];
                    if (it.is_list) {
                        if (it.head() == "rotate") ip.rot = it.number_at(1);
                        continue;
                    }
                    atoms.push_back(it.atom);
                }
                if (atoms.size() < 4) throw ParseError("malformed (pin ...) in image " + im->atom_at(1), pin->line);
                ip.padstack = atoms[0];
                ip.id = atoms[1];
                double x = 0, y = 0;
                if (!parse_number(atoms[2], x) || !parse_number(atoms[3], y))
                    throw ParseError("pin " + ip.id + " has non-numeric position", pin->line);
                ip.pos = checked({x * scale_, y * scale_}, pin->line);
                img.pins.push_back(std::move(ip));
            }
            for (const char* k : {"keepout", "via_keepout", "wire_keepout"}) {
                Keepout::Kind kind = std::string(k) == "keepout" ? Keepout::Kind::All
                                     : std::string(k) == "via_keepout" ? Keepout::Kind::Via
                                                                         : Keepout::Kind::Wire;
                for (const SNode* ko : im->find_all(k)) read_keepout_shapes(*ko, kind, img.keepouts);
            }
            if (images_.contains(im->atom_at(1))) loss(InputFact::Geometry, im->atom_at(1), "Duplicate image");
            images_[im->atom_at(1)] = std::move(img);
        }
    }

    void read_keepout_shapes(const SNode& ko, Keepout::Kind kind, std::vector<ImageKeepout>& out) {
        std::string id;
        if (ko.size() > 1 && !ko.items[1].is_list) id = ko.items[1].atom;
        std::string label;
        std::string allowed_net;
        bool claimable = false;
        if (kind == Keepout::Kind::All && !id.empty()) parse_graphic_keepout_id(id, kind, label, allowed_net, claimable);
        else label = id;
        double clearance = -1.0;
        double via_clearance = -1.0;
        if (ko.find_all("rule").size() > 1 || ko.find("layer_rule"))
            loss(InputFact::Rules, id, "Unsupported keepout rule scope or precedence");
        if (const SNode* rule = ko.find("rule")) {
            double dummy_w = 0;
            read_rules(rule, dummy_w, clearance, kind == Keepout::Kind::Mask);
            if (kind == Keepout::Kind::Mask) {
                for (const SNode* c : rule->find_all("clearance")) {
                    const SNode* type = c->find("type");
                    if (type && type->atom_at(1) == "via_via")
                        via_clearance = std::max(via_clearance, length(*c, 1));
                }
            }
        }
        if (kind == Keepout::Kind::Mask) clearance = std::max(0.0, clearance);
        std::vector<std::pair<std::string, Shape>> outers;
        struct WindowEntry {
            std::vector<int> layers;
            Shape shape;
        };
        std::vector<WindowEntry> windows;
        for (const auto& item : ko.items) {
            if (!item.is_list) continue;
            if (item.head() == "rule" || item.head() == "layer_rule") continue;
            if (item.head() == "window") {
                for (const auto& w : item.items) {
                    if (!w.is_list) continue;
                    std::string wlayer;
                    std::vector<Shape> wshapes;
                    if (!read_shape(w, wlayer, wshapes)) {
                        loss(InputFact::Geometry, id, "Unsupported keepout window");
                        board_.warnings.push_back("keepout window: unsupported shape '" + w.head() + "' ignored");
                        continue;
                    }
                    bool known = false;
                    std::vector<int> wlayers = resolve_layer_set(wlayer, known);
                    if (!known) {
                        loss(InputFact::Layers, wlayer, "Unknown keepout window layer");
                        board_.warnings.push_back("keepout window on unknown layer '" + wlayer + "' ignored");
                        continue;
                    }
                    for (auto& ws : wshapes) windows.push_back({wlayers, std::move(ws)});
                }
                continue;
            }
            std::string layer;
            std::vector<Shape> shapes;
            if (!read_shape(item, layer, shapes)) {
                loss(InputFact::Geometry, id, "Unsupported keepout shape " + item.head());
                continue;
            }
            for (auto& s : shapes) outers.emplace_back(layer, std::move(s));
        }
        if (!ko.find("window")) {
            for (auto& [layer, s] : outers) out.push_back({kind, std::move(layer), std::move(s), clearance, allowed_net, label, via_clearance, claimable});
            return;
        }
        // Resolve outer and window layer sets independently by layer type ("pcb" = all copper,
        // "signal" = signal layers, "power" = power layers, named = that single layer) and
        // intersect them per layer before subtracting any window.
        auto has_layer = [](const std::vector<int>& ls, int l) { return std::find(ls.begin(), ls.end(), l) != ls.end(); };
        const std::size_t nl = board_.layers.size();
        for (auto& [layer, s] : outers) {
            bool known = false;
            const std::vector<int> olayers = resolve_layer_set(layer, known);
            if (!known) {
                out.push_back({kind, std::move(layer), std::move(s), clearance, allowed_net, label, via_clearance, claimable});
                continue;
            }
            if (olayers.empty()) continue;
            budget_.expand(olayers.size(), 1 + s.pts.size() + windows.size());
            for (const auto& window : windows) budget_.expand(olayers.size(), window.shape.pts.size());
            // Collect per-layer matching window indices.
            std::vector<std::vector<std::size_t>> per_layer(olayers.size());
            for (std::size_t k = 0; k < olayers.size(); ++k)
                for (std::size_t wi = 0; wi < windows.size(); ++wi)
                    if (has_layer(windows[wi].layers, olayers[k])) per_layer[k].push_back(wi);
            // If the outer targets every copper layer with an identical window set on all layers,
            // preserve a single all-layer keepout entry; otherwise emit one entry per targeted layer.
            bool uniform_all = (olayers.size() == nl);
            for (std::size_t k = 1; uniform_all && k < per_layer.size(); ++k)
                if (per_layer[k] != per_layer[0]) uniform_all = false;
            if (uniform_all && (layer == "signal" || layer == "power" || layer == "pcb")) {
                for (std::size_t wi : per_layer[0]) s.holes.push_back(windows[wi].shape);
                // A syntactically windowed rule area is never a board-outline cutout, even
                // when no window matches this stack. "pcb" preserves the all-layer span.
                out.push_back({kind, "pcb", std::move(s), clearance, allowed_net, label, via_clearance, claimable});
            } else {
                for (std::size_t k = 0; k < olayers.size(); ++k) {
                    Shape ls = s;
                    for (std::size_t wi : per_layer[k]) ls.holes.push_back(windows[wi].shape);
                    out.push_back({kind, board_.layers[static_cast<std::size_t>(olayers[k])].name, std::move(ls), clearance, allowed_net, label, via_clearance, claimable});
                }
            }
        }
    }

    void add_keepout(const ImageKeepout& ko, const Shape& s, int layer_override = -2, bool is_hole = false) {
        auto layers = layer_override == -2 ? resolve_layers(ko.layer) : std::vector<int>{layer_override};
        if (layers.empty()) {
            loss(InputFact::Layers, ko.layer, "Unknown keepout layer");
            board_.warnings.push_back("keepout on unknown layer '" + ko.layer + "' ignored");
            return;
        }
        for (int l : layers) {
            const std::size_t idx = board_.keepouts.size();
            board_.keepouts.push_back(
                {ko.kind, l, s, ko.clearance, -1, ko.name, ko.via_clearance, ko.claimable, Keepout::Source::Other, is_hole});
            if (!ko.allowed_net.empty()) keepout_allowed_nets_.push_back({idx, ko.allowed_net});
        }
    }

    void resolve_keepout_nets() {
        for (const auto& [idx, net_name] : keepout_allowed_nets_) {
            if (idx >= board_.keepouts.size()) continue;
            int ni = board_.net_index(net_name);
            if (ni >= 0) board_.keepouts[idx].allowed_net = ni;
        }
    }

    // Only the simple, unnamed form written by KiCad and our exporters can be
    // a copy of a native rule area. Never infer this for an image or a rule override.
    bool exported_polygon(const SNode& node) const {
        if (node.size() < 3 || node.items[1].is_list || !node.items[1].atom.empty()) return false;
        const auto& outer = node.items[2];
        if (outer.head() != "polygon" || outer.atom_at(2) != "0" || board_.layer_index(outer.atom_at(1)) < 0)
            return false;
        for (std::size_t i = 3; i < node.size(); ++i) {
            const auto& window = node.items[i];
            if (window.head() != "window" || window.size() != 2) return false;
            const auto& poly = window.items[1];
            if (poly.head() != "polygon" || poly.atom_at(1) != outer.atom_at(1) || poly.atom_at(2) != "0")
                return false;
        }
        return true;
    }

    void read_structure_keepouts(const SNode& s) {
        const auto* parser = root_.find("parser");
        const auto* host = parser ? parser->find("host_cad") : nullptr;
        const auto* version = parser ? parser->find("host_version") : nullptr;
        const bool kicad_export = host && (host->atom_at(1) == "KiCad's Pcbnew" ||
                                           (host->atom_at(1) == "HyperRoute" && version && version->atom_at(1) == "noswig"));
        for (const char* k : {"keepout", "via_keepout", "wire_keepout"}) {
            Keepout::Kind kind = std::string(k) == "keepout" ? Keepout::Kind::All
                                 : std::string(k) == "via_keepout" ? Keepout::Kind::Via
                                                                     : Keepout::Kind::Wire;
            std::vector<ImageKeepout> tmp;
            for (const SNode* node : s.find_all(k)) {
                tmp.clear();
                read_keepout_shapes(*node, kind, tmp);
                const bool candidate = kicad_export && tmp.size() == 1 && exported_polygon(*node);
                for (const auto& ko : tmp) {
                    // KiCad writes board cutouts on "signal". Rule areas name their copper layer.
                    if (ko.kind == Keepout::Kind::All && ko.layer == "signal" && ko.shape.holes.empty())
                        board_.cutouts.push_back(ko.shape);
                    const auto before = board_.keepouts.size();
                    add_keepout(ko, ko.shape);
                    if (candidate && board_.keepouts.size() == before + 1)
                        board_.keepouts.back().source = Keepout::Source::DsnPolygon;
                }
            }
        }
    }

    // Polygon outline of a plane or window; empty if the shape isn't a polygon.
    std::vector<Vec2> plane_polygon(const SNode& n, std::string& layer) {
        if (n.head() != "polygon") return {};
        layer = n.atom_at(1);
        auto pts = coords(n, 3);
        if (pts.size() >= 2 && pts.front().x == pts.back().x && pts.front().y == pts.back().y) pts.pop_back();
        if (pts.size() < 3) return {};
        return pts;
    }

    static double polygon_area2(const std::vector<Vec2>& pts) {
        if (pts.size() < 3) return 0.0;
        double sum = 0.0;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const Vec2& a = pts[i];
            const Vec2& b = pts[(i + 1) % pts.size()];
            sum += a.x * b.y - b.x * a.y;
        }
        return sum;
    }

    static std::string format_window_location(int line, const std::vector<Vec2>& pts) {
        std::ostringstream ss;
        ss.imbue(std::locale::classic());
        if (!pts.empty()) {
            ss << "at (" << (pts.front().x / 1000.0) << ", " << (pts.front().y / 1000.0) << ") mm";
            if (pts.size() >= 2 && (pts.back().x != pts.front().x || pts.back().y != pts.front().y)) {
                ss << "..(" << (pts.back().x / 1000.0) << ", " << (pts.back().y / 1000.0) << ") mm";
            }
            ss << " (line " << line << ")";
        } else {
            ss << "at line " << line;
        }
        return ss.str();
    }

    void read_planes(const SNode& s) {
        for (const SNode* pl : s.find_all("plane")) {
            if (pl->size() < 3 || pl->items[1].is_list) {
                loss(InputFact::Geometry, "plane", "Incomplete plane");
                continue;
            }
            const std::string& net_name = pl->items[1].atom;
            int net = board_.net_index(net_name);
            if (net < 0) {
                loss(InputFact::Nets, net_name, "Unknown plane net");
                board_.warnings.push_back("plane for unknown net '" + net_name + "' ignored");
                continue;
            }
            Plane plane;
            plane.net = net;
            std::string layer;
            // Read the outer polygon first so windows listed before or after it validate against its layer.
            for (const auto& item : pl->items) {
                if (!item.is_list || item.head() == "window") continue;
                if (plane.outline.empty()) plane.outline = plane_polygon(item, layer);
            }
            if (plane.outline.empty()) {
                loss(InputFact::Geometry, net_name, "Missing plane outline");
                board_.warnings.push_back("plane for net '" + net_name + "' has no polygon outline; ignored");
                continue;
            }
            plane.layer = board_.layer_index(layer);
            if (plane.layer < 0) {
                loss(InputFact::Layers, layer, "Unknown plane layer");
                board_.warnings.push_back("plane on unknown layer '" + layer + "' ignored");
                continue;
            }
            for (const auto& item : pl->items) {
                if (!item.is_list || item.head() != "window") continue;
                bool has_shape = false;
                for (const auto& w : item.items) {
                    if (!w.is_list) continue;
                    has_shape = true;
                    if (w.head() == "polygon") {
                        const std::string wl = w.atom_at(1);
                        auto raw = coords(w, 3);
                        std::vector<Vec2> pts;
                        pts.reserve(raw.size());
                        for (const Vec2& p : raw) {
                            if (pts.empty() || p.x != pts.back().x || p.y != pts.back().y) pts.push_back(p);
                        }
                        if (pts.size() >= 2 && pts.front().x == pts.back().x && pts.front().y == pts.back().y)
                            pts.pop_back();
                        const std::string loc = format_window_location(w.line, pts);
                        if (wl != layer) {
                            loss(InputFact::Geometry, net_name,
                                 "Invalid plane window on layer '" + wl + "' (expected '" + layer + "') " + loc);
                            continue;
                        }
                        if (pts.empty()) {
                            loss(InputFact::Geometry, net_name, "Invalid plane window (empty polygon) " + loc);
                            continue;
                        }
                        // A zero-area cutout (e.g. a 2-point degenerate hole exported by KiCad) removes
                        // no copper when KiCad fills the zone, so ignoring only this window keeps the plane safe.
                        if (pts.size() < 3 || std::fabs(polygon_area2(pts)) <= 1e-6) {
                            board_.warnings.push_back("plane '" + net_name + "' on " + layer +
                                                      ": ignored zero-area plane window (" +
                                                      std::to_string(pts.size()) + " points) " + loc);
                            continue;
                        }
                        plane.windows.push_back(std::move(pts));
                    } else if (w.head() == "rect") {
                        const std::string wl = w.atom_at(1);
                        const double x0 = num(w, 2), y0 = num(w, 3), x1 = num(w, 4), y1 = num(w, 5);
                        const std::string loc = format_window_location(w.line, {{x0, y0}, {x1, y1}});
                        if (wl != layer) {
                            loss(InputFact::Geometry, net_name,
                                 "Invalid plane window on layer '" + wl + "' (expected '" + layer + "') " + loc);
                            continue;
                        }
                        if (x0 == x1 || y0 == y1) {
                            board_.warnings.push_back("plane '" + net_name + "' on " + layer +
                                                      ": ignored zero-area plane window (rect) " + loc);
                            continue;
                        }
                        plane.windows.push_back(Shape::rect(x0, y0, x1, y1).pts);
                    } else {
                        loss(InputFact::Geometry, net_name,
                             "Invalid plane window (unsupported shape '" + w.head() + "') at line " +
                                 std::to_string(w.line));
                    }
                }
                if (!has_shape) {
                    loss(InputFact::Geometry, net_name,
                         "Invalid plane window (empty window) at line " + std::to_string(item.line));
                }
            }
            board_.planes.push_back(std::move(plane));
        }
    }

    void read_vias(const SNode& s) {
        if (const SNode* v = s.find("via"))
            for (std::size_t i = 1; i < v->size(); ++i)
                if (!v->items[i].is_list) structure_vias_.push_back(v->items[i].atom);
    }

    // Build a ViaPadstack from a library padstack. Returns false (warning when `warn` is true)
    // if missing or not a set of circles; throws ParseError if the encoded drill is invalid.
    bool parse_via_padstack(const std::string& name, ViaPadstack& out, bool warn) {
        auto it = padstacks_.find(name);
        if (it == padstacks_.end()) {
            if (warn) board_.warnings.push_back("via padstack '" + name + "' not found in library");
            return false;
        }
        out = {};
        out.name = name;
        int top = static_cast<int>(board_.layers.size()), bot = -1;
        bool ok = true;
        for (const auto& sh : it->second.shapes) {
            if (sh.shape.kind != Shape::Kind::Circle || resolve_layers(sh.layer).empty()) ok = false;
            out.diameter = std::max(out.diameter, sh.shape.r * 2);
            for (int l : resolve_layers(sh.layer)) {
                if (l == -1) {
                    top = 0;
                    bot = static_cast<int>(board_.layers.size()) - 1;
                } else {
                    top = std::min(top, l);
                    bot = std::max(bot, l);
                }
            }
        }
        if (!ok || bot < 0) {
            if (warn) board_.warnings.push_back("via padstack '" + name + "' is not a set of circles; ignored");
            return false;
        }
        out.top = top;
        out.bot = bot;
        // An explicit single layer in a DSN must survive the legacy 0/0 through default.
        if (top == bot) out.layer_from = out.layer_to = top;
        out.drill = via_drill_from_name(name);
        if (!valid_length_um(out.drill))
            throw ParseError("via drill length is out of range for padstack '" + name + "'", it->second.line);
        if (warn && out.drill > out.diameter)
            loss(InputFact::Spans, name, "Via drill exceeds pad diameter");
        return true;
    }

    // Look up (or create) a ViaPadstack entry for a padstack name.
    int via_index(const std::string& name) {
        for (std::size_t i = 0; i < board_.vias.size(); ++i)
            if (board_.vias[i].name == name) return static_cast<int>(i);
        ViaPadstack v;
        if (!parse_via_padstack(name, v, /*warn=*/true)) return -1;
        board_.vias.push_back(v);
        return static_cast<int>(board_.vias.size()) - 1;
    }

    bool is_through(int via) const {
        const int nl = static_cast<int>(board_.layers.size());
        return via >= 0 && resolve_via_span(board_.vias[via], nl).is_full_through(nl);
    }

    void read_placement(const SNode& pl) {
        int nl = static_cast<int>(board_.layers.size());
        for (const SNode* comp : pl.find_all("component")) {
            const std::string& image_name = comp->atom_at(1);
            auto it = images_.find(image_name);
            if (it == images_.end()) {
                loss(InputFact::Geometry, image_name, "Missing component image");
                board_.warnings.push_back("component image '" + image_name + "' not in library");
                continue;
            }
            const Image& img = it->second;
            for (const SNode* place : comp->find_all("place")) {
                std::vector<std::string> atoms;
                for (std::size_t i = 1; i < place->size(); ++i)
                    if (!place->items[i].is_list) atoms.push_back(place->items[i].atom);
                if (atoms.empty()) throw ParseError("(place ...) without a reference", place->line);
                const std::string ref = atoms[0];
                if (atoms.size() < 3) {
                    loss(InputFact::Geometry, ref, "Missing component position");
                    board_.warnings.push_back("component " + ref + " is not placed; skipped");
                    continue;
                }
                Transform xf;
                double x = 0, y = 0;
                if (!parse_number(atoms[1], x) || !parse_number(atoms[2], y))
                    throw ParseError("component " + ref + " has non-numeric position", place->line);
                xf.offset = checked({x * scale_, y * scale_}, place->line);
                if (atoms.size() > 3 && atoms[3] != "back" && atoms[3] != "front")
                    loss(InputFact::Geometry, ref, "Unknown component side");
                bool back = atoms.size() > 3 && atoms[3] == "back";
                xf.mirror_x = back;
                if (atoms.size() > 4) {
                    double r = 0;
                    if (!parse_number(atoms[4], r)) throw ParseError("component " + ref + " has non-numeric rotation", place->line);
                    xf.rot_deg = r;
                }
                if (!ref_first_pad_.emplace(ref, board_.pads.size()).second)
                    loss(InputFact::Nets, ref, "Duplicate component reference");
                budget_.expand(img.pins.size() + img.keepouts.size(), 1);
                for (const auto& pin : img.pins) {
                    Pad pad;
                    pad.ref = ref;
                    pad.pin = pin.id;
                    pad.pos = checked(xf.apply(pin.pos), place->line);
                    auto ps = padstacks_.find(pin.padstack);
                    if (ps == padstacks_.end()) {
                        board_.warnings.push_back("padstack '" + pin.padstack + "' for " + ref + "-" + pin.id + " not found");
                    } else {
                        Transform pin_xf;
                        pin_xf.rot_deg = pin.rot;
                        pin_xf.offset = pin.pos;
                        for (const auto& sh : ps->second.shapes) {
                            budget_.expand(1, 1 + sh.shape.pts.size());
                            Shape s = xf.apply(pin_xf.apply(sh.shape));
                            checked(s.a, place->line);
                            checked(s.b, place->line);
                            for (auto p : s.pts) checked(p, place->line);
                            if (resolve_layers(sh.layer).empty())
                                loss(InputFact::Geometry, sh.layer, "Unknown pad layer");
                            for (int l : resolve_layers(sh.layer)) {
                                int ll = (back && l >= 0) ? nl - 1 - l : l;
                                pad.copper.push_back({ll, s});
                            }
                        }
                    }
                    if (pad.copper.empty()) loss(InputFact::Geometry, ref + "-" + pin.id, "Missing pad copper");
                    board_.pads.push_back(std::move(pad));
                }
                for (const auto& ko : img.keepouts) {
                    budget_.expand(1, ko.shape.pts.size() + ko.shape.holes.size());
                    for (const auto& hole : ko.shape.holes) budget_.expand(1, hole.pts.size());
                    if (resolve_layers(ko.layer).empty()) loss(InputFact::Layers, ko.layer, "Unknown image keepout layer");
                    Shape s = xf.apply(ko.shape);
                    const bool image_npth_hole = ko.kind == Keepout::Kind::All && ko.name.empty() &&
                                                 ko.shape.kind == Shape::Kind::Circle && ko.shape.holes.empty() &&
                                                 ko.layer == "signal";
                    for (int l : resolve_layers(ko.layer)) {
                        int ll = (back && l >= 0) ? nl - 1 - l : l;
                        add_keepout(ko, s, ll, image_npth_hole && ll < 0);
                    }
                }
            }
        }
    }

    struct PinMatch {
        int pad;
        bool exact;
    };

    // Keep the distinction between a named image pin and a further pad of the same number.
    std::vector<PinMatch> pads_of(const std::string& ref, const std::string& pin) const {
        std::vector<PinMatch> found;
        auto it = ref_first_pad_.find(ref);
        if (it == ref_first_pad_.end()) return found;
        for (std::size_t i = it->second; i < board_.pads.size() && board_.pads[i].ref == ref; ++i) {
            const std::string& id = board_.pads[i].pin;
            if (id == pin || (id.size() > pin.size() && id.compare(0, pin.size(), pin) == 0 && id[pin.size()] == '@'))
                found.push_back({static_cast<int>(i), id == pin});
        }
        return found;
    }

    // Resolve a pin reference, "REF-PIN". Written with a quoted id (`"TA-101"-1`, `U1-"A-1"`)
    // the token says which hyphen separates the two (SNode::pin_dash). Written bare, or quoted
    // as a whole, either part may itself hold a '-': take the first hyphen that names a pad.
    std::vector<PinMatch> resolve_pin(const SNode& token) const {
        const std::string& refpin = token.atom;
        if (token.pin_dash >= 0) {
            const std::size_t dash = static_cast<std::size_t>(token.pin_dash);
            return pads_of(refpin.substr(0, dash), refpin.substr(dash + 1));
        }
        for (std::size_t dash = refpin.find('-'); dash != std::string::npos; dash = refpin.find('-', dash + 1)) {
            auto found = pads_of(refpin.substr(0, dash), refpin.substr(dash + 1));
            if (!found.empty()) return found;
        }
        return {};
    }

    void read_network(const SNode& nw) {
        if (nw.find("class_class") || nw.find("rule") || nw.find("layer_rule"))
            loss(InputFact::Rules, "network", "Unsupported network constraint");
        const auto nets = nw.find_all("net");
        std::set<std::string> names;
        // An explicit reference to N@k owns that pad, even if it occurs after N or in
        // another net. Only unlisted copies inherit the base pin's membership.
        std::vector<bool> explicitly_named(board_.pads.size(), false);
        for (const SNode* n : nets) {
            if (const SNode* pins = n->find("pins")) {
                for (std::size_t i = 1; i < pins->size(); ++i) {
                    if (pins->atom_at(i).find('@') == std::string::npos) continue;
                    for (PinMatch match : resolve_pin(pins->items[i]))
                        if (match.exact) explicitly_named[match.pad] = true;
                }
            }
        }
        std::vector<int> pad_in_net(board_.pads.size(), -1);
        for (const SNode* n : nets) {
            Net net;
            net.name = n->atom_at(1);
            if (net.name.empty() || !names.insert(net.name).second || n->find_all("pins").size() > 1)
                loss(InputFact::Nets, net.name, "Ambiguous net name");
            if (n->find("rule") || n->find("layer_rule"))
                loss(InputFact::Rules, net.name, "Unsupported net rule");
            net.width = board_.default_width;
            net.clearance = board_.default_clearance;
            int idx = static_cast<int>(board_.nets.size());
            int named = 0, missing = 0;  // pin references of this net that name a pad, and that do not
            if (const SNode* pins = n->find("pins")) {
                for (std::size_t i = 1; i < pins->size(); ++i) {
                    const std::string& ref = pins->atom_at(i);
                    const auto pads = resolve_pin(pins->items[i]);
                    if (pads.empty()) {
                        // Never dropped quietly: the net is short of a pad the design connects,
                        // so the board cannot be reported as routed in full (Board::pins_not_found).
                        board_.warnings.push_back("net " + net.name + ": pin " + ref + " not found");
                        board_.pins_not_found.push_back({idx, ref});
                        ++missing;
                    } else {
                        ++named;
                    }
                    for (PinMatch match : pads) {
                        // The alias resolves even if every matching copy is assigned explicitly.
                        if (!match.exact && explicitly_named[match.pad]) continue;
                        const int p = match.pad;
                        // Keep each physical pad once per net, while preserving distinct physical
                        // pads that share a printed pin number.
                        if (pad_in_net[p] == idx) continue;
                        pad_in_net[p] = idx;
                        if (board_.pads[p].net >= 0 && board_.pads[p].net != idx) {
                            loss(InputFact::Nets, ref, "Conflicting net assignments");
                            board_.warnings.push_back("pin " + ref + " is listed in more than one net");
                        }
                        board_.pads[p].net = idx;
                        net.pads.push_back(p);
                    }
                }
            }
            // A net of n pins is n - 1 connections. Each pin that is not found takes one away,
            // except that a net with no pin found had only n - 1 to lose.
            board_.connections_not_attempted += named > 0 ? missing : std::max(0, missing - 1);
            board_.nets.push_back(std::move(net));
        }
        int default_via = -1;
        for (const auto& name : structure_vias_) {
            if (default_via < 0) {
                int v = via_index(name);
                if (is_through(v)) default_via = v;
            } else {
                ViaPadstack unused;
                (void)parse_via_padstack(name, unused, /*warn=*/false);
            }
        }
        for (auto& net : board_.nets) net.via = default_via;
        for (const SNode* c : nw.find_all("class")) {
            std::string cname = c->atom_at(1);
            if (c->find_all("rule").size() > 1 || c->find("layer_rule") || c->find_all("circuit").size() > 1)
                loss(InputFact::Rules, cname, "Unsupported class rule precedence");
            double width = board_.default_width, clearance = board_.default_clearance;
            read_rules(c->find("rule"), width, clearance);
            int via = default_via;
            if (const SNode* circuit = c->find("circuit")) {
                for (const auto& field : circuit->items)
                    if (field.is_list && (field.head() != "use_via" || field.size() != 2))
                        loss(InputFact::Rules, cname, "Unsupported circuit constraint");
                if (circuit->find_all("use_via").size() > 1)
                    loss(InputFact::Rules, cname, "Ambiguous class via");
                if (const SNode* uv = circuit->find("use_via")) {
                    int v = via_index(uv->atom_at(1));
                    if (is_through(v))
                        via = v;
                    else {
                        loss(InputFact::Rules, cname, "Cannot apply the specified class via");
                        if (v >= 0)
                            board_.warnings.push_back("class " + cname + ": via " + uv->atom_at(1) +
                                                      " is not a through via; using the default via");
                    }
                }
            }
            for (std::size_t i = 2; i < c->size(); ++i) {
                if (c->items[i].is_list) continue;
                int ni = board_.net_index(c->items[i].atom);
                if (ni < 0) continue;
                auto& net = board_.nets[ni];
                if (!net.class_name.empty() && net.class_name != cname)
                    loss(InputFact::Rules, net.name, "Ambiguous class precedence");
                net.width = width;
                net.clearance = clearance;
                net.via = via;
                net.class_name = cname;
            }
        }
        for (const auto& net : board_.nets)
            if (net.via < 0 && net.pads.size() > 1)
                board_.warnings.push_back("net " + net.name + " has no usable through via; it can only use one layer per connection");
    }

    int copper_net(const SNode& item) {
        const auto* net = item.find("net");
        int id = net ? board_.net_index(net->atom_at(1)) : -1;
        if (id < 0 || item.find_all("net").size() != 1)
            loss(InputFact::Nets, net ? net->atom_at(1) : item.head(), "Unresolved copper net");
        const auto* type = item.find("type");
        const auto* locked = item.find("locked");
        if ((locked && (locked->size() != 2 || locked->atom_at(1) != "no")) || item.find("lock") ||
            item.find_all("locked").size() > 1 || item.find_all("type").size() > 1 ||
            (type && type->atom_at(1) != "protect" && type->atom_at(1) != "fix" && type->atom_at(1) != "route"))
            loss(InputFact::Locks, item.head(), "Unknown copper lock");
        return id;
    }

    void read_wiring(const SNode& w) {
        auto locked = [](const SNode& item) {
            const SNode* type = item.find("type");
            return type && type->size() > 1 && !type->items[1].is_list &&
                   (type->items[1].atom == "protect" || type->items[1].atom == "fix");
        };
        for (const auto& item : w.items)
            if (item.is_list && item.head() != "wire" && item.head() != "via")
                loss(InputFact::Geometry, item.head(), "Unsupported wiring record");
        for (const SNode* wire : w.find_all("wire")) {
            int net = copper_net(*wire);
            if (!wire->find("path") && !wire->find("polyline_path"))
                loss(InputFact::Geometry, "wire", "Missing wire path");
            for (const auto& item : wire->items) {
                if (!item.is_list || item.head() == "net" || item.head() == "type" ||
                    item.head() == "lock" || item.head() == "locked") continue;
                if (item.head() != "path" && item.head() != "polyline_path") {
                    loss(InputFact::Geometry, item.head(), "Unsupported wire shape");
                    continue;
                }
                FixedWire fw;
                fw.net = net;
                fw.locked = locked(*wire);
                fw.layer = board_.layer_index(item.atom_at(1));
                fw.width = length(item, 2);
                fw.pts = coords(item, 3);
                if (fw.layer < 0 || fw.pts.empty() || !fw.width)
                    loss(InputFact::Geometry, item.atom_at(1), "Invalid wire layer, path or width");
                if (fw.layer < 0 || fw.pts.empty()) {
                    board_.warnings.push_back("existing wire on unknown layer ignored");
                    continue;
                }
                board_.fixed_wires.push_back(std::move(fw));
            }
        }
        for (const SNode* via : w.find_all("via")) {
            FixedVia fv;
            fv.locked = locked(*via);
            fv.padstack = via_index(via->atom_at(1));
            fv.pos = {num(*via, 2), num(*via, 3)};
            fv.net = copper_net(*via);
            for (const auto& field : via->items)
                if (field.is_list && field.head() != "net" && field.head() != "type" &&
                    field.head() != "lock" && field.head() != "locked")
                    loss(InputFact::Spans, via->atom_at(1), "Unsupported via attribute " + field.head());
            // Existing blind and buried vias use the library bounds, even if a class
            // cannot use that padstack for a new through via.
            if (fv.padstack < 0 || resolve_via_span(board_, fv).layer_step() <= 0)
                loss(InputFact::Spans, via->atom_at(1), "Unresolved existing via span");
            if (fv.padstack >= 0) board_.fixed_vias.push_back(fv);
        }
    }
};

}  // namespace

static BoardInput import_dsn(std::string_view text, std::string source, bool inspect_unknown_units) {
    InputBudget{}.member(text.size(), text.size());
    auto root = parse_sexpr(text);
    Board board;
    try {
        board = DsnReader(root).read(inspect_unknown_units);
    } catch (const std::length_error& e) {
        // The file was read. Its records exceed the expansion budget.
        throw ParseError(e.what(), root.line);
    }
    board.input->source = {source.empty() ? board.name : std::move(source), input_sha256(text), "dsn"};
    if (!board.pad_clearances.empty()) {
        const auto& file = board.input->source;
        const auto outline = [](const PadClearance& pc) { return pc.uuid.starts_with("HR_OUTLINE_V1_"); };
        if (std::any_of(board.pad_clearances.begin(), board.pad_clearances.end(), outline))
            board.input->supplements.push_back({file.name, file.sha256, "HR_OUTLINE_V1 custom pad outlines"});
        if (!std::all_of(board.pad_clearances.begin(), board.pad_clearances.end(), outline))
            board.input->supplements.push_back({file.name, file.sha256, "HR_PAD_V1 local pad clearances"});
    }
    return {std::move(board), std::move(root)};
}

BoardInput read_dsn_input(std::string_view text, std::string source) {
    return import_dsn(text, std::move(source), true);
}

Board read_dsn(std::string_view text) {
    return import_dsn(text, {}, false).board;
}

double via_drill_from_name(const std::string& name) {
    // Pattern written by KiCad: Via[<top>-<bot>]_<diameter>:<drill>_um
    std::size_t colon = name.rfind(':');
    std::size_t us = name.rfind('_');
    if (colon == std::string::npos || us == std::string::npos || us < colon) return 0;
    std::string unit = name.substr(us + 1);
    double scale = unit_to_um(unit);
    if (scale == 0) return 0;
    double v = 0;
    auto token = std::string_view(name).substr(colon + 1, us - colon - 1);
    const auto first = token.find_first_not_of(" \t\r\n\f\v");
    if (first == std::string_view::npos) return 0;
    token.remove_prefix(first);
    std::string_view magnitude(token);
    if (!magnitude.empty() && (magnitude.front() == '+' || magnitude.front() == '-')) magnitude.remove_prefix(1);
    if (magnitude.empty()) return 0;
    if (magnitude.find_first_of(".0123456789") != 0) {
        // Only whole, case-insensitive non-finite spellings are invalid measurements.
        // Other names, including "info" and "nanometer", mean an unknown drill.
        if (magnitude.size() == 3 || magnitude.size() == 8) {
            std::string word(magnitude);
            for (char& c : word) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (word == "inf" || word == "infinity" || word == "nan") return std::numeric_limits<double>::quiet_NaN();
        }
        return 0;
    }
    if (token.find_first_not_of("0123456789+-.eE") != std::string::npos || !parse_number(token, v))
        return std::numeric_limits<double>::quiet_NaN();
    return v * scale;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open '" + path + "'");
    std::string data;
    char chunk[16384];
    while (in.read(chunk, sizeof chunk) || in.gcount()) {
        auto count = static_cast<std::size_t>(in.gcount());
        if (count > InputBudget{}.bytes - data.size()) throw std::length_error("input.limit: file is too large");
        data.append(chunk, count);
    }
    if (!in.eof() || in.bad()) throw std::runtime_error("cannot read '" + path + "'");
    return data;
}

}  // namespace kr
