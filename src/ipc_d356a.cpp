// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ipc_d356a.hpp"

#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Point = IpcD356aPoint;
using Kind = Point::Kind;
using Nm = std::int64_t;
constexpr Nm metric = 1000;
constexpr Nm imperial = 2540;

void require(bool valid, const std::string& reason) {
    if (!valid) throw std::invalid_argument("IPC-D-356A: " + reason);
}

bool printable(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= ' ' && c <= '~'; });
}

bool field(std::string_view s, std::size_t limit) {
    return s.size() <= limit && printable(s) && !s.ends_with(' ') && !s.starts_with(' ');
}

bool blind(const Point& p, int layers) {
    return p.kind == Kind::ViaSpan && (p.first_layer == 1 || p.last_layer == layers);
}

void validate(const Point& p, int layers) {
    require(layers >= 2 && layers <= 99, "invalid copper layer count");
    require(field(p.reference, 6) && !p.reference.empty() && field(p.pin, 4), "invalid reference or pin");
    require(field(p.net, 66), "unrepresentable net name: " + p.net);
    require(p.mask >= 0 && p.mask <= 3 && p.rotation >= 0 && p.rotation < 360, "mask or rotation");
    constexpr Nm bound = 999999 * imperial;
    require(p.x_nm >= -bound && p.x_nm <= bound && p.y_nm >= -bound && p.y_nm <= bound,
            "position outside record range");
    const bool span = p.kind == Kind::ViaSpan;
    if (span) {
        require(p.first_layer >= 1 && p.first_layer < p.last_layer && p.last_layer <= layers &&
                !(p.first_layer == 1 && p.last_layer == layers), "invalid blind/buried span");
        const int side = p.first_layer == 1 ? 1 : p.last_layer == layers ? 2 : 0;
        require(p.access == side && (side != 0 || p.mask == 3), "inconsistent via access");
    } else {
        require(p.first_layer == 0 && p.last_layer == 0, "unexpected layer span");
        if (p.kind == Kind::Surface) {
            require(p.access == 1 || p.access == 2, "surface access");
        } else {
            require((p.kind == Kind::Through || p.kind == Kind::Tooling) && p.access == 0,
                    "unsupported type or access");
        }
    }
    const bool buried = span && !blind(p, layers);
    require(buried ? p.width_nm == 0 && p.height_nm == 0 && p.rotation == 0
                   : p.width_nm > 0 && p.height_nm >= 0, "invalid land dimensions");
    require(p.width_nm <= 9999 * imperial && p.height_nm <= 9999 * imperial &&
            p.drill_nm <= 9999 * imperial, "dimension outside record range");
    require(p.kind == Kind::Surface ? p.drill_nm == 0 : p.drill_nm > 0, "drill/type mismatch");
    require(p.kind != Kind::Tooling || p.net.empty(), "connected non-plated hole");
}

std::string digits(Nm n, std::size_t length) {
    const std::string s = std::to_string(n);
    require(n >= 0 && s.size() <= length, "number does not fit field");
    return std::string(length - s.size(), '0') + s;
}

std::string dimension(Nm nm, std::size_t length = 4) {
    require(nm % metric == 0, "off the metric grid");
    return digits(nm / metric, length);
}

std::string coordinate(Nm nm) {
    return (nm < 0 ? "-" : "+") + dimension(std::abs(nm), 6);
}

// Reserve the complete Mxxxx namespace, including names that look like an
// alias themselves. Resolving once (never recursively) preserves these names.
bool alias_code(std::string_view s) {
    return s.size() == 5 && s[0] == 'M' && s.find(' ') == s.npos;
}

std::string pad_right(std::string s, std::size_t width) {
    require(s.size() <= width, "field overflow");
    s.resize(width, ' ');
    return s;
}

std::string record(const Point& p, const std::string& net, bool continuation) {
    std::string r = continuation ? "027" : std::to_string(static_cast<int>(p.kind));
    r += pad_right(continuation ? "" : net, 17) + pad_right(p.reference, 6);
    r += p.pin.empty() ? "     M" : "-" + pad_right(p.pin, 4) + " ";
    if (!continuation && p.drill_nm != 0)
        r += "D" + dimension(p.drill_nm) + (p.kind == Kind::Tooling ? "U" : "P");
    else
        r += "      ";
    r += "A" + digits(p.access, 2) + "X" + coordinate(p.x_nm) + "Y" + coordinate(p.y_nm);
    if (continuation || p.kind != Kind::ViaSpan)
        r += "X" + dimension(p.width_nm) + "Y" + dimension(p.height_nm) + "R" + digits(p.rotation, 3);
    else
        r += std::string(14, ' ');
    if (!continuation) {
        r += " S" + digits(p.mask, 1);
        if (p.kind == Kind::ViaSpan)
            r += "L" + digits(p.first_layer, 2) + "L" + digits(p.last_layer, 2);
    }
    return r;
}

Nm snapped(double um) {
    require(std::isfinite(um) && std::abs(um) < 1'000'000, "board dimension outside metric range");
    return std::llround(um) * metric;
}

int pad_mask(const KiCadSExpr& pad) {
    const auto* layers = pad.find("layers");
    require(layers != nullptr, "missing pad layer list");
    int mask = 3;
    for (std::size_t i = 1; i < layers->size(); ++i) {
        const auto& name = layers->atom_at(i);
        if (name == "*.Mask" || name == "F.Mask") mask &= ~1;
        if (name == "*.Mask" || name == "B.Mask") mask &= ~2;
    }
    return mask;
}

}  // namespace

std::string export_ipc_d356a(const IpcD356aNetlist& netlist) {
    auto points = netlist.points;
    require(!points.empty(), "empty netlist");
    std::map<std::string, std::string> aliases;
    for (const auto& p : points) {
        validate(p, netlist.copper_layers);
        if (p.net.size() > 14 || p.net == "N/C" || alias_code(p.net) || p.net.find(' ') != p.net.npos)
            aliases.try_emplace(p.net);
    }
    std::sort(points.begin(), points.end());
    std::string text;
    const auto emit = [&](const std::string& line) { text += pad_right(line, 80) + "\n"; };
    emit("P  JOB   BARE_BOARD");
    emit("P  CODE  00");
    emit("P  UNITS CUST 1");
    emit("P  VER   IPC-D-356A");
    emit("P  IMAGE PRIMARY");
    emit("C  COPPER_LAYERS " + digits(netlist.copper_layers, 2));
    int next = 0;
    for (auto& [name, alias] : aliases) {
        alias = "M" + digits(++next, 4);
        emit("P  NNAME" + alias + " " + name);
    }
    for (const auto& p : points) {
        const auto it = aliases.find(p.net);
        emit(record(p, it != aliases.end() ? it->second : p.net.empty() ? "N/C" : p.net, false));
        if (blind(p, netlist.copper_layers)) emit(record(p, "", true));
    }
    emit("999");
    return text;
}

std::string export_ipc_d356a(const KiCadPcb& board) {
    const auto layers = board.copper_layer_names();
    require(layers.size() >= 2 && layers.size() <= 99, "unsupported board stack");
    IpcD356aNetlist result;
    result.copper_layers = static_cast<int>(layers.size());
    Vec2 origin{};
    if (const auto* setup = board.root.find("setup")) {
        if (const auto* aux = setup->find("aux_axis_origin"))
            origin = {aux->number_at(1) * 1000, aux->number_at(2) * 1000};
    }
    auto locate = [&](Point& p, Vec2 pos) {
        p.x_nm = snapped(pos.x - origin.x);
        p.y_nm = snapped(origin.y - pos.y);
    };

    // The physical pad model retains copper only. Join back to the parsed
    // layer list by source offset so that a missing mask opening stays closed.
    std::map<std::size_t, const KiCadSExpr*> source;
    for (const auto& item : board.root.items) {
        if (item.head() == "footprint" || item.head() == "module")
            for (const auto* pad : item.find_all("pad")) source.emplace(pad->byte_start, pad);
    }
    for (const auto& fp : board.footprints) {
        for (const auto& pad : fp.pads) {
            const bool surface = pad.pad_type == "smd" || pad.pad_type == "connect";
            const bool tooling = pad.pad_type == "np_thru_hole";
            require(surface || tooling || pad.pad_type == "thru_hole", "unsupported pad type");
            require(pad.drill_offset_um.x == 0 && pad.drill_offset_um.y == 0, "offset drill");
            const auto raw = source.find(pad.byte_start);
            require(raw != source.end(), "missing pad mask evidence");
            if (surface && pad.has_layer_list && pad.copper_layers.empty()) {
                const auto* list = raw->second->find("layers");
                require(list && list->size() > 1 && pad.net_name.empty(), "missing pad copper");
                for (std::size_t i = 1; i < list->size(); ++i)
                    require(!list->atom_at(i).ends_with(".Cu"), "unknown copper layer");
                continue;  // paste or mask only
            }
            Point p;
            p.mask = pad_mask(*raw->second);
            p.kind = surface ? Kind::Surface : tooling ? Kind::Tooling : Kind::Through;
            p.reference = pad.footprint_ref;
            p.pin = pad.pad_number;
            p.net = pad.net_name;
            locate(p, pad.position_um);
            if (surface) {
                require(pad.copper_layers.size() == 1 && (pad.on_layer(layers.front()) ||
                        pad.on_layer(layers.back())), "ambiguous surface pad");
                p.access = pad.on_layer(layers.front()) ? 1 : 2;
            }
            p.width_nm = snapped(pad.size_um.x);
            if (pad.pad_shape != "circle") p.height_nm = snapped(pad.size_um.y);
            p.drill_nm = snapped(pad.drill_um);
            if (pad.drill_is_oval) {
                require(tooling && pad.drill_size_um.x == pad.size_um.x &&
                        pad.drill_size_um.y == pad.size_um.y, "unsupported slot geometry");
                p.drill_nm = std::min(p.width_nm, p.height_nm);
            }
            require(std::isfinite(pad.rotation_deg) && std::trunc(pad.rotation_deg) == pad.rotation_deg,
                    "fractional pad rotation");
            p.rotation = (360 - static_cast<int>(std::fmod(pad.rotation_deg, 360))) % 360;
            result.points.push_back(p);
        }
    }
    const auto layer_index = [&](const std::string& name) {
        const auto it = std::find(layers.begin(), layers.end(), name);
        require(it != layers.end(), "unknown via layer");
        return 1 + static_cast<int>(it - layers.begin());
    };
    for (const auto& via : board.vias) {
        require(via.padstack_raw.empty() && via.backdrill_start_layer.empty(), "complex via");
        Point p;
        p.reference = "VIA";
        p.net = via.net_name;
        locate(p, via.position_um);
        p.drill_nm = snapped(via.drill_um);
        const int a = layer_index(via.start_layer), b = layer_index(via.end_layer);
        const int first = std::min(a, b), last = std::max(a, b);
        const auto protection = board.effective_protection(via);
        const bool front = first != 1 || protection.tent_front == ViaFeature::Yes ||
                           protection.cover_front == ViaFeature::Yes;
        const bool back = last != result.copper_layers || protection.tent_back == ViaFeature::Yes ||
                          protection.cover_back == ViaFeature::Yes;
        p.mask = (front ? 1 : 0) | (back ? 2 : 0);
        if (first == 1 && last == result.copper_layers) {
            p.kind = Kind::Through;
        } else {
            p.kind = Kind::ViaSpan;
            p.first_layer = first;
            p.last_layer = last;
            p.access = first == 1 ? 1 : last == result.copper_layers ? 2 : 0;
        }
        if (p.kind == Kind::Through || p.access != 0) p.width_nm = snapped(via.size_um);
        result.points.push_back(p);
    }
    return export_ipc_d356a(result);
}

namespace {

std::string_view trimmed(std::string_view s) {
    return s.substr(0, s.find_last_not_of(' ') + 1);
}

int number(std::string_view s) {
    int value = 0;
    require(!s.empty() && s.size() <= 6, "numeric width");
    for (char c : s) {
        require(c >= '0' && c <= '9', "expected decimal digits");
        value = 10 * value + (c - '0');
    }
    return value;
}

Nm position(std::string_view s, Nm step) {
    require(s.front() == '+' || s.front() == '-', "missing coordinate sign");
    return (s.front() == '-' ? -step : step) * number(s.substr(1));
}

void read_land(Point& p, std::string_view r, Nm step) {
    require(r[57] == 'X' && r[62] == 'Y' && r[67] == 'R', "land columns");
    p.width_nm = step * number(r.substr(58, 4));
    p.height_nm = step * number(r.substr(63, 4));
    p.rotation = number(r.substr(68, 3));
}

Point read_site(std::string_view r, Nm step, const std::map<std::string, std::string>& aliases) {
    Point p;
    const auto type = r.substr(0, 3);
    require(type == "317" || type == "327" || type == "367" || type == "307", "unsupported record");
    p.kind = static_cast<Kind>(number(type));
    const std::string net(trimmed(r.substr(3, 14)));
    require(!net.empty() && r.substr(17, 3) == "   ", "net field");
    if (alias_code(net)) {
        const auto it = aliases.find(net);
        require(it != aliases.end(), "undefined alias " + net);
        p.net = it->second;
    } else if (net != "N/C") {
        p.net = net;
    }
    p.reference = trimmed(r.substr(20, 6));
    p.pin = trimmed(r.substr(27, 4));
    require(p.pin.empty() ? r[26] == ' ' && r[31] == 'M' : r[26] == '-' && r[31] == ' ',
            "pin or midpoint columns");
    if (p.kind == Kind::Surface) {
        require(r.substr(32, 6) == "      ", "surface drill");
    } else {
        require(r[32] == 'D' && r[37] == (p.kind == Kind::Tooling ? 'U' : 'P'), "drill plating");
        p.drill_nm = step * number(r.substr(33, 4));
    }
    require(r[38] == 'A' && r[41] == 'X' && r[49] == 'Y' && r.substr(71, 2) == " S", "site columns");
    p.access = number(r.substr(39, 2));
    p.x_nm = position(r.substr(42, 7), step);
    p.y_nm = position(r.substr(50, 7), step);
    p.mask = number(r.substr(73, 1));
    if (p.kind == Kind::ViaSpan) {
        require(trimmed(r.substr(57, 14)).empty() && r[74] == 'L' && r[77] == 'L', "via span columns");
        p.first_layer = number(r.substr(75, 2));
        p.last_layer = number(r.substr(78, 2));
    } else {
        require(trimmed(r.substr(74)).empty(), "extra site data");
        read_land(p, r, step);
    }
    return p;
}

}  // namespace

IpcD356aNetlist parse_ipc_d356a(std::string_view text) {
    IpcD356aNetlist result;
    Nm step = 0;
    bool version = false, primary = false, stack = false, ended = false;
    std::map<std::string, std::string> aliases;
    std::set<std::string> names;
    std::string_view pending;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto r = text.substr(0, newline);
        text.remove_prefix(newline == text.npos ? text.size() : newline + 1);
        if (r.ends_with('\r')) r.remove_suffix(1);
        require(!ended && r.size() <= 80 && printable(r), "bad line or data after EOF");
        const auto line = trimmed(r);
        if (!pending.empty()) {
            require(r.size() == 80 && r.starts_with("027") && trimmed(r.substr(3, 17)).empty() &&
                    r.substr(20, 12) == pending.substr(20, 12) && trimmed(r.substr(32, 6)).empty() &&
                    r.substr(38, 19) == pending.substr(38, 19) && trimmed(r.substr(71)).empty(),
                    "missing or mismatched blind surface record");
            auto& p = result.points.back();
            read_land(p, r, step);
            validate(p, result.copper_layers);
            pending = {};
        } else if (line.starts_with("C  COPPER_LAYERS ")) {
            require(!stack && result.points.empty() && line.size() == 19, "stack declaration");
            stack = true;
            result.copper_layers = number(line.substr(17));
        } else if (line.starts_with("C ")) {
            continue;
        } else if (line.starts_with("P  ")) {
            require(result.points.empty(), "late parameter");
            if (line == "P  UNITS CUST 1" || line == "P  UNITS CUST 0") {
                require(!step, "duplicate units");
                step = line.back() == '1' ? metric : imperial;
            } else if (line == "P  IMAGE PRIMARY") {
                require(!primary, "duplicate image");
                primary = true;
            } else if (line == "P  VER   IPC-D-356A") {
                require(!version, "duplicate version");
                version = true;
            } else if (line.starts_with("P  NNAME")) {
                require(line.size() > 14 && line[13] == ' ', "bad alias declaration");
                const std::string code(line.substr(8, 5)), name(line.substr(14));
                require(alias_code(code) && field(name, 66) && names.insert(name).second &&
                        aliases.emplace(code, name).second, "ambiguous alias");
            } else {
                require(line.starts_with("P  JOB   ") || line == "P  CODE  00" || line == "P  arrayDim   N",
                        "unsupported parameter");
            }
        } else if (line == "999") {
            ended = true;
        } else {
            require(version && primary && step && r.size() == 80, "missing header or short record");
            Point p = read_site(r, step, aliases);
            require(alias_code(trimmed(r.substr(3, 14))) || !names.contains(p.net), "aliased and literal net");
            if (blind(p, result.copper_layers)) pending = r;
            else validate(p, result.copper_layers);
            result.points.push_back(std::move(p));
        }
    }
    require(ended && !result.points.empty(), "empty or incomplete file");
    return result;
}

namespace {

using Location = std::pair<Nm, Nm>;

Location rotate(Location xy, int degrees) {
    const auto [x, y] = xy;
    switch (degrees) {
    case 0: return {x, y};
    case 90: return {-y, x};
    case 180: return {-x, -y};
    default: return {y, -x};  // 270
    }
}

Point to_local(Point p, const PanelCamInstance& instance) {
    const auto [x, y] = rotate({p.x_nm - instance.dx_nm, p.y_nm - instance.dy_nm},
                               (360 - instance.rotation) % 360);
    p.x_nm = instance.mirror ? -x : x;
    p.y_nm = y;
    const bool oriented = p.kind != Kind::ViaSpan && !(p.reference == "VIA" && p.pin.empty());
    if (oriented) p.rotation = (p.rotation + instance.rotation) % 360;
    if (instance.mirror) {
        if (oriented) p.rotation = (540 - p.rotation) % 360;
        if (p.access != 0) p.access = 3 - p.access;
        p.mask = ((p.mask & 1) << 1) | ((p.mask & 2) >> 1);
        if (p.kind == Kind::ViaSpan) {
            const int count = instance.golden.copper_layers;
            std::swap(p.first_layer, p.last_layer);
            p.first_layer = count + 1 - p.first_layer;
            p.last_layer = count + 1 - p.last_layer;
        }
    }
    return p;
}

std::string describe(const Point& p) {
    return p.reference + "-" + p.pin + " net=" + (p.net.empty() ? "(isolated)" : p.net) +
           " at " + std::to_string(p.x_nm) + "," + std::to_string(p.y_nm) + " nm";
}

}  // namespace

PanelCamAudit verify_panel_cam_equivalence(const std::vector<PanelCamInstance>& instances,
                                           const IpcD356aNetlist& panel) {
    PanelCamAudit audit;
    std::map<Location, const PanelCamInstance*> owners;
    std::map<std::string, std::multiset<Point>> remaining;
    try {
        require(!instances.empty(), "no panel instances");
        for (const auto& instance : instances) {
            const auto& id = instance.id;
            require(!id.empty() && id.find('/') == id.npos && field(id, 64) &&
                    remaining.try_emplace(id).second, "invalid or duplicate instance " + id);
            require(instance.rotation >= 0 && instance.rotation < 360 && instance.rotation % 90 == 0,
                    id + ": invalid rotation");
            constexpr Nm limit = 2 * 999999 * imperial;
            require(instance.dx_nm >= -limit && instance.dx_nm <= limit &&
                    instance.dy_nm >= -limit && instance.dy_nm <= limit, id + ": translation out of range");
            require(instance.golden.copper_layers == panel.copper_layers &&
                    !instance.golden.points.empty(), id + ": empty golden or stack mismatch");
            for (const auto& p : instance.golden.points) {
                validate(p, panel.copper_layers);
                const auto [x, y] = rotate({instance.mirror ? -p.x_nm : p.x_nm, p.y_nm}, instance.rotation);
                const Location pos{x + instance.dx_nm, y + instance.dy_nm};
                const auto [it, inserted] = owners.emplace(pos, &instance);
                require(inserted || it->second == &instance, id + ": site overlaps " + it->second->id);
                remaining.at(id).insert(p);
            }
        }
        for (const auto& site : panel.points) {
            const auto found = owners.find({site.x_nm, site.y_nm});
            if (found == owners.end()) {
                audit.errors.push_back("unexpected panel site " + describe(site));
                continue;
            }
            const auto& instance = *found->second;
            const auto& id = instance.id;
            try {
                validate(site, panel.copper_layers);
            } catch (const std::invalid_argument& error) {
                audit.errors.push_back(id + ": " + error.what());
                continue;
            }
            Point local = to_local(site, instance);
            if (!local.net.empty()) {
                const auto prefix = id + "/";
                if (!local.net.starts_with(prefix) || local.net.size() == prefix.size()) {
                    audit.errors.push_back(id + ": foreign or shared net " + describe(site));
                    continue;
                }
                local.net.erase(0, prefix.size());
            }
            auto& expected = remaining.at(id);
            const auto match = expected.find(local);
            if (match == expected.end()) {
                audit.errors.push_back(id + ": unexpected local site " + describe(local));
            } else {
                expected.erase(match);
                ++audit.matched;
            }
        }
        for (const auto& [id, sites] : remaining)
            for (const auto& p : sites) audit.errors.push_back(id + ": missing " + describe(p));
    } catch (const std::invalid_argument& error) {
        audit.errors.push_back(error.what());
    }
    std::sort(audit.errors.begin(), audit.errors.end());
    return audit;
}

}  // namespace kr
