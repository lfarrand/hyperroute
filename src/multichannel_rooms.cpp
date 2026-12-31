// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multichannel_rooms.hpp"
#include "kr/checkpoint.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/input_sha256.hpp"
#include "kr/portable_from_chars.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
void require_room(bool ok, const std::string &why) {
    if (!ok) throw std::invalid_argument(why);
}

std::string substitute(std::string_view text, const RoomNames &values, std::string_view open = "{") {
    std::string out;
    for (;;) {
        const auto pos = text.find(open);
        if (open == "{") require_room(text.find('}') >= pos, "unexpected closing brace");
        out += text.substr(0, pos);
        if (pos == text.npos) return out;
        text.remove_prefix(pos + open.size());
        const auto end = text.find('}');
        auto it = values.find(std::string(text.substr(0, end)));
        require_room(end != text.npos && it != values.end(), "invalid or missing parameter");
        out += it->second;
        text.remove_prefix(end + 1);
    }
}

struct RepeatParser {
    std::string_view rest;
    int count;
    std::vector<std::pair<int, int>> ranges;
    std::string sheet;

    void spaces() { rest.remove_prefix(std::min(rest.size(), rest.find_first_not_of(" \n\r\t"))); }
    bool take(std::string_view token) {
        spaces();
        if (!rest.starts_with(token)) return false;
        rest.remove_prefix(token.size());
        return true;
    }
    void expect(std::string_view token) { require_room(take(token), "expected " + std::string(token)); }
    int index() {
        if (take("N")) {
            require_room(count > 0, "missing repeat count");
            return count;
        }
        int n = 0;
        const auto result = std::from_chars(rest.data(), rest.data() + rest.size(), n);
        require_room(result.ec == std::errc{}, "invalid repeat index");
        rest.remove_prefix(static_cast<size_t>(result.ptr - rest.data()));
        return n;
    }
    void parse(int depth = 0) {
        require_room(depth < 32, "repeat nesting too deep");
        expect("Repeat");
        expect("(");
        spaces();
        if (rest.starts_with("Repeat(") || rest.starts_with("Repeat "))
            parse(depth + 1);
        else {
            sheet = rest.substr(0, rest.find_first_of(", \t\r\n"));
            require_room(!sheet.empty() && sheet.find_first_of("()/") == sheet.npos, "missing sheet");
            rest.remove_prefix(sheet.size());
        }
        expect(",");
        int first = index();
        expect(",");
        int last = index();
        expect(")");
        require_room(first >= 0 && last >= first && last <= 1000000, "invalid channel range");
        ranges.emplace_back(first, last);
        spaces();
    }
};

std::string net_at(const RepeatSheet &spec, const std::string &name, int i, int first, int last) {
    const auto dots = name.find("..");
    if (dots == name.npos) {
        require_room(name.find_first_of("[]") == name.npos, "invalid bus range");
        return spec.shared.contains(name) ? name
                                          : substitute(spec.net_format, {{"net", name}, {"index", std::to_string(i)}});
    }
    require_room(dots > 0 && !spec.shared.contains(name), "invalid bus range");
    const bool bus = name.ends_with(']');
    const std::string suffix = bus ? "]" : "";
    const auto begin = name.find_last_not_of("0123456789", dots - 1);
    require_room(begin != name.npos && (!bus || name[begin] == '['), "invalid net range");
    require_room(!bus || (begin > 0 && name.find_first_of("[]") == begin), "invalid bus name");
    const auto prefix = name.substr(0, begin + 1);
    const auto rhs = bus ? "" : prefix;
    const auto lhs = prefix + std::to_string(first) + ".." + rhs;
    require_room(name == lhs + std::to_string(last) + suffix ||
                     (name == lhs + "N" + suffix && (!spec.count || spec.count == last)), "net range mismatch");
    return prefix + std::to_string(i) + suffix;
}

RoomNames bijection(const RoomNames &a, const RoomNames &b) {
    RoomNames result;
    std::set<std::string> used;
    require_room(a.size() == b.size(), "different role counts");
    for (const auto &[role, value] : a) {
        auto it = b.find(role);
        require_room(it != b.end() && !role.empty() && !value.empty() && !it->second.empty() &&
                         used.insert(it->second).second && result.emplace(value, it->second).second,
                     "non-bijective role " + role);
    }
    return result;
}

template <class F> void edges(const std::vector<Vec2> &p, F visit) {
    for (size_t i = 0; i < p.size(); ++i)
        visit(p[i], p[(i + 1) % p.size()]);
}

bool finite_point(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

void check_boundary(const BoardRoom &room) {
    auto &p = room.boundary_um;
    double area = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        Vec2 a = p[i], b = p[(i + 1) % p.size()];
        require_room(finite_point(a) && norm(a - b) > 0 &&
                         (cross(b-a, p[(i+2)%p.size()]-b) != 0 || dot(b-a, p[(i+2)%p.size()]-b) > 0), "invalid room vertex");
        area += cross(a, b);
        for (size_t j = i + 2; j < p.size(); ++j)
            if (i || j + 1 != p.size())
                require_room(!segments_intersect(a, b, p[j], p[(j + 1) % p.size()]), "crossed room");
    }
    require_room(!room.name.empty() && !room.binding.empty() && p.size() >= 3 && std::isfinite(area) && area != 0, "invalid room");
}
} // namespace

std::vector<ChannelInstance> compile_channels(const RepeatSheet &sheet) {
    RepeatParser parser{sheet.expression, sheet.count, {}, {}};
    parser.parse();
    require_room(parser.rest.empty(), "trailing repeat input");
    require_room(!sheet.refs.empty() && !sheet.nets.empty(), "empty channel definition");
    for (const auto& name : sheet.shared)
        require_room(std::find(sheet.nets.begin(), sheet.nets.end(), name) != sheet.nets.end(), "unknown shared net");
    std::vector<std::string> paths{parser.sheet};
    for (auto it = parser.ranges.rbegin(); it != parser.ranges.rend(); ++it) {
        std::vector<std::string> next;
        auto [a, b] = *it;
        require_room(paths.size() <= 1000000u / static_cast<unsigned>(b - a + 1), "too many channels");
        for (auto &p : paths)
            for (int j = a; j <= b; ++j)
                next.push_back(p + "/CH" + std::to_string(j));
        paths.swap(next);
    }
    const int first = parser.ranges.size() == 1 ? parser.ranges.front().first : 1;
    std::set<std::string> refs, nets = sheet.shared;
    std::vector<ChannelInstance> result;
    for (auto &path : paths) {
        const int i = first + static_cast<int>(result.size());
        ChannelInstance c;
        c.path = path;
        c.shared = sheet.shared;
        c.slice.channel_index = i;
        for (const auto &role : sheet.refs) {
            auto value = substitute(sheet.ref_format, {{"ref", role}, {"index", std::to_string(i)}});
            require_room(refs.insert(value).second && c.refs.emplace(role, value).second, "duplicate refdes");
            c.slice.refs.push_back(value);
        }
        for (const auto &role : sheet.nets) {
            auto value = net_at(sheet, role, i, first, first + static_cast<int>(paths.size()) - 1);
            require_room((sheet.shared.contains(role) ? value == role : nets.insert(value).second) &&
                             c.nets.emplace(role, value).second,
                         "duplicate net");
        }
        bijection(c.refs, c.refs);
        bijection(c.nets, c.nets);
        result.push_back(std::move(c));
    }
    return result;
}

ChannelMapping channel_mapping(const ChannelInstance &from, const ChannelInstance &to) {
    require_room(from.slice.channel_index != to.slice.channel_index && from.path != to.path, "duplicate channel");
    auto nets = bijection(from.nets, to.nets);
    require_room(from.shared == to.shared, "different shared nets");
    for (const auto& [role, name] : from.nets) {
        if (from.shared.contains(role))
            require_room(name == role && nets.at(name) == name, "changed shared net");
        else
            require_room(!nets.contains(nets.at(name)), "local net reused across channels");
    }
    return {bijection(from.refs, to.refs), std::move(nets)};
}

std::string room_scope(std::string_view name) {
    require_room(!name.empty() && name.find_first_not_of(' ') != name.npos &&
                     name.find_first_of("*?") == name.npos, "invalid room name");
    std::string result = "InRoom('";
    for (char c : name) {
        require_room(static_cast<unsigned char>(c) >= 32, "invalid room name");
        if (c == '\\' || c == '\'') result += '\\';
        result += c;
    }
    return result + "')";
}

std::string BoardRoom::scope() const {
    check_boundary(*this);
    return room_scope(name);
}

RuleAreaSpec BoardRoom::rule_area() const {
    scope();
    RuleAreaSpec area;
    area.name = name;
    area.is_room = true;
    area.outline_um = boundary_um;
    return area;
}

bool BoardRoom::contains(Vec2 p) const {
    return boundary_um.size() >= 3 && finite_point(p) &&
           (point_in_polygon(p, boundary_um) || dist_point_polyline_closed(p, boundary_um) <= kZeroGap);
}

bool BoardRoom::contains(const Shape &shape) const {
    if (shape.kind == Shape::Kind::Polygon) {
        bool ok = shape.pts.size() >= 3;
        edges(shape.pts, [&](Vec2 a, Vec2 b) { ok = ok && contains(Shape::capsule(a, b, 0)); });
        return ok;
    }
    const Vec2 a = shape.a, b = shape.kind == Shape::Kind::Circle ? a : shape.b, d = b - a;
    if (!contains(a) || !contains(b) || !(shape.r >= 0)) return false;
    std::vector<double> cuts{0, 1};
    bool ok = true;
    edges(boundary_um, [&](Vec2 x, Vec2 y) {
        if (dist_segment_segment(a, b, x, y) + kZeroGap < shape.r) ok = false;
        const auto det = cross(d, y - x);
        if (det != 0 && segments_intersect(a, b, x, y)) cuts.push_back(std::clamp(cross(x - a, y - x) / det, 0., 1.));
    });
    std::sort(cuts.begin(), cuts.end());
    for (size_t i = 1; i < cuts.size(); ++i)
        if (!contains(a + d * ((cuts[i] + cuts[i - 1]) / 2))) return false;
    return ok;
}
bool BoardRoom::contains(const KiCadArc &arc) const {
    bool ok = arc.width_um >= 0 && contains(arc.start_um) && contains(arc.end_um);
    std::vector<double> cuts{0, 1};
    edges(boundary_um, [&](Vec2 a, Vec2 b) {
        if (arc.edge_intersections(a, b, cuts) + kZeroGap < arc.width_um / 2) ok = false;
    });
    std::sort(cuts.begin(), cuts.end());
    for (size_t i = 1; i < cuts.size(); ++i)
        if (!contains(arc.point_at((cuts[i] + cuts[i - 1]) / 2))) return false;
    return ok;
}
bool BoardRoom::contains(const KiCadPad &pad) const { return contains(pad.copper_shape_world()); }
bool BoardRoom::contains(const KiCadVia &via) const {
    return contains(Shape::circle(via.position_um, via.size_um / 2));
}
bool BoardRoom::contains(const KiCadSegment &track) const {
    return contains(Shape::capsule(track.start_um, track.end_um, track.width_um / 2));
}
bool BoardRoom::contains(const KiCadZone &zone) const { return contains(zone.area()); }

std::vector<KiCadPcb> copy_room_formats(const ChannelInstance &from, const BoardRoom &source, Vec2 anchor,
                                        const KiCadPcb &fragment, const std::vector<RoomTarget> &targets,
                                        const std::vector<std::string> &copper) {
    check_boundary(source);
    require_room(source.binding == from.path && finite_point(anchor) && copper.size() >= 2 &&
                     std::set<std::string>(copper.begin(), copper.end()).size() == copper.size(),
                 "invalid source or stack");
    const auto source_nets = bijection(from.nets, from.nets);
    std::set<std::string> declared;
    for (const auto &net : fragment.nets)
        if (!net.name.empty())
            require_room(source_nets.contains(net.name) && declared.insert(net.name).second,
                         "invalid fragment net " + net.name);
    std::set<int> indices{from.slice.channel_index};
    std::set<std::string> paths{from.path}, refs, local_nets;
    for (auto &[role, ref] : from.refs)
        refs.insert(ref);
    std::vector<KiCadPcb> result;
    for (const auto &target : targets) {
        check_boundary(target.room);
        const auto &channel = target.channel;
        const auto map = channel_mapping(from, channel);
        require_room(indices.insert(channel.slice.channel_index).second && paths.insert(channel.path).second &&
                         target.room.binding == channel.path && target.quarter_turns >= 0 && target.quarter_turns < 4 &&
                         finite_point(target.anchor_um),
                     "invalid target or duplicate channel");
        KiCadPcb out;
        std::map<std::string, int> ids;
        for (auto &[original, name] : map.nets) {
            require_room(from.shared.contains(original) || local_nets.insert(name).second,
                         "target channels share a local net");
            int id = static_cast<int>(ids.size()) + 1;
            ids.emplace(original, id);
            out.nets.push_back({id, name});
        }
        auto point = [&](Vec2 p) {
            Vec2 d = p - anchor;
            if (target.flip) d.x = -d.x;
            for (int j = 0; j < target.quarter_turns; ++j)
                d = {-d.y, d.x};
            return d + target.anchor_um;
        };
        auto angle = [&](double deg) {
            double a = std::fmod((target.flip ? 180 - deg : deg) - 90 * target.quarter_turns, 360.);
            require_room(std::isfinite(a), "invalid rotation");
            return a < 0 ? a + 360 : a;
        };
        auto layer = [&](std::string &s) {
            auto it = std::find(copper.begin(), copper.end(), s);
            require_room(it != copper.end(), "unmapped copper layer " + s);
            if (target.flip) s = *(copper.rbegin() + (it - copper.begin()));
        };
        auto reset = [](auto &item) {
            item.uuid.clear();
            item.byte_start = item.byte_end = 0;
        };
        auto remap = [&](auto &item) {
            require_room(source.contains(item) && ids.contains(item.net_name),
                         "outside source or unmapped net " + item.net_name);
            item.net_id = ids.at(item.net_name);
            item.net_name = map.nets.at(item.net_name);
            reset(item);
        };
        auto place = [&](auto &item, auto &dest) {
            require_room(target.room.contains(item), "copper outside target");
            item.top_level_index = 0;
            dest.push_back(std::move(item));
        };
        for (auto fp : fragment.footprints) {
            require_room(map.refs.contains(fp.reference) && source.contains(fp.position_um), "unmapped footprint");
            fp.reference = map.refs.at(fp.reference);
            require_room(refs.insert(fp.reference).second, "duplicate footprint");
            reset(fp);
            fp.top_level_index = 0;
            fp.position_um = point(fp.position_um);
            fp.rotation_deg = angle(fp.rotation_deg);
            layer(fp.layer);
            require_room(target.room.contains(fp.position_um), "outside target");
            for (auto &pad : fp.pads) {
                if (!pad.net_name.empty())
                    remap(pad);
                else {
                    require_room(pad.net_id <= 0 && source.contains(pad), "unresolved pad");
                    reset(pad);
                }
                pad.zone_connect_start = pad.zone_connect_end = pad.thermal_gap_start = pad.thermal_gap_end = 0;
                pad.thermal_bridge_start = pad.thermal_bridge_end = 0;
                pad.footprint_ref = fp.reference;
                pad.position_um = point(pad.position_um);
                if (target.flip) {
                    pad.local_position_um.y *= -1;
                    pad.drill_offset_um.y *= -1;
                }
                pad.rotation_deg = angle(pad.rotation_deg);
                for (auto &l : pad.copper_layers)
                    if (l != "*.Cu") layer(l);
                require_room(target.room.contains(pad), "pad outside target");
            }
            out.footprints.push_back(std::move(fp));
        }
        require_room(out.footprints.size() == map.refs.size(), "missing footprint");
        auto track = [&](auto &s) {
            remap(s);
            s.start_um = point(s.start_um);
            s.end_um = point(s.end_um);
            layer(s.layer);
        };
        for (auto s : fragment.segments) {
            track(s);
            place(s, out.segments);
        }
        for (auto a : fragment.arcs) {
            track(a);
            a.mid_um = point(a.mid_um);
            place(a, out.arcs);
        }
        for (auto via : fragment.vias) {
            remap(via);
            via.position_um = point(via.position_um);
            layer(via.start_layer);
            layer(via.end_layer);
            for (auto &l : via.span_layers)
                layer(l);
            for (auto *l : {&via.backdrill_start_layer, &via.backdrill_end_layer})
                if (!l->empty()) layer(*l);
            if (target.flip) {
                require_room(via.padstack_raw.empty() && via.protection_raw.empty(), "cannot mirror opaque via stack");
                std::swap(via.protection.tent_front, via.protection.tent_back);
                std::swap(via.protection.cover_front, via.protection.cover_back);
                std::swap(via.protection.plug_front, via.protection.plug_back);
                std::swap(via.start_layer, via.end_layer);
                std::reverse(via.span_layers.begin(), via.span_layers.end());
            }
            place(via, out.vias);
        }
        for (auto z : fragment.zones) {
            const auto original = z.net_name;
            check_boundary({"pour", original, z.outline_um});
            remap(z);
            require_room(!z.layers.empty() && !z.is_keepout, "unmapped pour");
            for (auto &l : z.layers)
                layer(l);
            auto ring = [&](auto &points) {
                require_room(points.size() >= 3 && source.contains(Shape::polygon(points)), "invalid source polygon");
                for (auto &p : points)
                    p = point(p);
                require_room(target.room.contains(Shape::polygon(points)), "pour outside target");
            };
            ring(z.outline_um);
            for (auto &hole : z.cutouts_um)
                ring(hole);
            for (auto &fill : z.filled_polygons) {
                require_room(fill.net_name.empty() || fill.net_name == original, "inconsistent fill net");
                layer(fill.layer);
                require_room(std::find(z.layers.begin(), z.layers.end(), fill.layer) != z.layers.end(),
                             "fill outside zone layers");
                fill.net_name = z.net_name;
                fill.zone_uuid.clear();
                ring(fill.pts_um);
                fill.bbox_um = Shape::polygon(fill.pts_um).bbox();
            }
            place(z, out.zones);
        }
        result.push_back(std::move(out));
    }
    return result;
}

std::string archive_snippet(const DesignSnippet &s) {
    check_boundary(s.room);
    std::string payload;
    auto add = [&](const std::string &v) { payload += std::to_string(v.size()) + ":" + v; };
    auto table = [&](const RoomNames &entries) {
        add(std::to_string(entries.size()));
        for (auto &[key, value] : entries) {
            add(key);
            add(value);
        }
    };
    add(s.schematic);
    add(s.pcb);
    add(s.room.name);
    add(s.room.binding);
    add(std::to_string(s.room.boundary_um.size()));
    for (auto p : s.room.boundary_um)
        for (double d : {p.x, p.y}) {
            char buf[64];
            auto end = std::to_chars(buf, buf + sizeof buf, d);
            add(std::string(buf, end.ptr));
        }
    table(s.room.overrides);
    table(s.pin_nets);
    return input_sha256(payload) + payload;
}

static DesignSnippet unpack(std::string_view archive, const RoomNames* parameters) {
    require_room(archive.size() >= 64 && input_sha256(archive.substr(64)) == archive.substr(0, 64),
                 "snippet digest mismatch");
    archive.remove_prefix(64);
    auto number = []<class T>(std::string_view text, T &value) {
        auto end = text.data() + text.size();
        auto r = kr::from_chars_portable(text.data(), end, value);
        require_room(r.ec == std::errc{} && r.ptr == end, "invalid snippet number");
    };
    auto read = [&]() {
        size_t size = 0;
        auto pos = archive.find(':');
        require_room(pos != archive.npos, "missing length");
        number(archive.substr(0, pos), size);
        archive.remove_prefix(pos + 1);
        require_room(size <= archive.size(), "truncated snippet");
        auto str = archive.substr(0, size);
        archive.remove_prefix(size);
        return parameters ? substitute(str, *parameters, "${") : std::string(str);
    };
    auto count = [&]() {
        size_t n = 0;
        number(read(), n);
        require_room(n <= archive.size(), "invalid count");
        return n;
    };
    auto table = [&](RoomNames &entries) {
        for (size_t n = count(); n; --n) {
            auto key = read();
            require_room(entries.emplace(key, read()).second, "duplicate snippet key");
        }
    };
    DesignSnippet s;
    s.schematic = read();
    s.pcb = read();
    s.room.name = read();
    s.room.binding = read();
    for (size_t n = count(); n; --n) {
        Vec2 p;
        number(read(), p.x);
        number(read(), p.y);
        s.room.boundary_um.push_back(p);
    }
    check_boundary(s.room);
    table(s.room.overrides);
    table(s.pin_nets);
    require_room(archive.empty() && !s.schematic.empty(), "invalid snippet");
    const auto& expected = s.pin_nets;
    const auto board = read_kicad_pcb(s.pcb);
    RoomNames actual;
    for (auto &fp : board.footprints)
        for (auto &pad : fp.pads)
            require_room(actual.emplace(fp.reference + "." + pad.pad_number, pad.net_name).second, "duplicate pad");
    require_room(actual == expected, "PCB pinout mismatch");
    std::set<std::string> nets;
    for (auto &[pin, net] : expected)
        if (!net.empty()) nets.insert(net);
    auto check_copper = [&](const auto &items) {
        for (auto &item : items)
            require_room(nets.contains(item.net_name), "snippet copper has no compatible pin");
    };
    check_copper(board.segments);
    check_copper(board.arcs);
    check_copper(board.vias);
    for (auto &zone : board.zones)
        if (!zone.is_keepout) require_room(nets.contains(zone.net_name), "snippet pour has no compatible pin");
    return s;
}

DesignSnippet paste_snippet(std::string_view archive, const RoomNames &parameters, const RoomNames &expected) {
    auto snippet = unpack(archive, &parameters);
    require_room(snippet.pin_nets == expected, "incompatible pinout");
    return snippet;
}

namespace {
RoomNames pins(const SchematicComponent& part) {
    RoomNames result;
    for (const auto& pin : part.pins)
        require_room(!pin.number.empty() && !pin.net_name.empty() && result.emplace(pin.number, pin.net_name).second,
                     "invalid pin on " + part.reference);
    require_room(!result.empty(), "missing pins");
    return result;
}

RoomNames references(const RoomChannel& channel) {
    RoomNames result;
    for (const auto& [role, part] : channel.parts)
        result.emplace(role, part.reference);
    return result;
}

void check_roles(const RoomChannel& source, const RoomChannel& target) {
    const auto nets = bijection(source.nets, target.nets);
    std::set<std::string> bound;
    bijection(references(source), references(target));
    require_room(source.shared == target.shared, "different shared nets");
    for (const auto& net : source.shared)
        require_room(nets.contains(net) && nets.at(net) == net, "changed shared net");
    for (const auto& [role, part] : source.parts) {
        const auto& other = target.parts.at(role);
        auto expected = pins(part);
        for (auto& [number, net] : expected) {
            require_room(nets.contains(net), "missing pin net");
            bound.insert(net);
            net = nets.at(net);
        }
        require_room(part.value == other.value && part.footprint == other.footprint && part.dnp == other.dnp &&
                         expected == pins(other),
                     "non-isomorphic role " + role);
    }
    require_room(bound.size() == nets.size(), "unbound channel net");
}

} // namespace

std::vector<RoomChannel> compile_circuits(const std::vector<RepeatCircuit>& sheets) {
    std::vector<RoomChannel> result;
    std::map<std::string, size_t> first;
    std::set<std::string> paths, refs, local, shared;
    for (const auto& spec : sheets) {
        auto sheet = spec.sheet;
        std::set<std::string> roles, nets;
        for (const auto& part : spec.parts) {
            require_room(roles.insert(part.reference).second, "duplicate role");
            for (const auto& [number, net] : pins(part))
                nets.insert(net);
        }
        auto derive = [](auto& names, const auto& expected) {
            if (names.empty()) names.assign(expected.begin(), expected.end());
            require_room(std::set<std::string>(names.begin(), names.end()) == expected, "incomplete sheet definition");
        };
        derive(sheet.refs, roles);
        derive(sheet.nets, nets);
        require_room(spec.size_um.x > 0 && spec.size_um.y > 0, "invalid room size");
        size_t slot = 0;
        for (auto& instance : compile_channels(sheet)) {
            auto& c = result.emplace_back();
            c.room.name = c.room.binding = instance.path;
            require_room(paths.insert(instance.path).second, "overlapping channel ranges");
            const Vec2 a = spec.origin_um + spec.pitch_um * static_cast<double>(slot++), b = a + spec.size_um;
            c.room.boundary_um = {a, {b.x, a.y}, b, {a.x, b.y}};
            c.room.scope();
            c.slice = instance.slice;
            c.shared = sheet.shared;
            c.nets = instance.nets;
            for (const auto& [key, name] : c.nets) {
                if (c.shared.contains(key)) {
                    require_room(!local.contains(name), "shared net collision");
                    shared.insert(name);
                } else {
                    require_room(!shared.contains(name) && local.insert(name).second, "duplicate local net");
                }
            }
            for (auto part : spec.parts) {
                const auto role = part.reference;
                part.reference = instance.refs.at(role);
                require_room(refs.insert(part.reference).second, "duplicate reference " + part.reference);
                part.uuid = deterministic_schematic_uuid(instance.path, role);
                part.path = "/" + deterministic_schematic_uuid("Repeat", instance.path) + "/" + part.uuid;
                part.sheetname = "/" + instance.path + "/";
                for (auto& pin : part.pins)
                    pin.net_name = c.nets.at(pin.net_name);
                c.parts.emplace(role, std::move(part));
            }
            auto entry = first.emplace(instance.path.substr(0, instance.path.find('/')), result.size() - 1);
            check_roles(result.at(entry.first->second), c);
        }
    }
    require_room(!result.empty(), "missing sheet");
    return result;
}

Vec2 RoomTransform::apply(Vec2 p) const {
    require_room(quarter_turns >= 0 && quarter_turns < 4 && finite_point(offset_um), "invalid transform");
    for (int i = 0; i < quarter_turns; ++i)
        p = {-p.y, p.x};
    return p + offset_um;
}

std::string RoomCommand::apply(std::string_view board, bool undo) const {
    require_room(board == (undo ? after : before), "stale room command");
    return undo ? before : after;
}

namespace {
std::string verified(const ZoneRefillInput& input, const ZoneRefillRunner& runner) {
    const auto board = read_kicad_pcb(input.board);
    if (std::none_of(board.zones.begin(), board.zones.end(), [](const auto& zone) { return !zone.is_keepout; })) {
        auto view = check_saved_board(input, runner);
        require_room(view.opens.empty() && view.violations.empty(), "room DRC failed");
        return input.board;
    }
    ZoneRefillPreview preview(input);
    auto result = preview.begin().run(runner);
    require_room(result.status() == ZoneRefillStatus::Verified && result.refilled().opens.empty() &&
                     result.refilled().violations.empty() && preview.apply(result),
                 "room refill or DRC failed: " + result.reason());
    return preview.saved_bytes();
}

const KiCadFootprint& footprint(const KiCadPcb& board, const SchematicComponent& part) {
    const auto* fp = board.find_footprint(part.reference);
    require_room(fp && fp->library_id == part.footprint && fp->value == part.value && fp->dnp == part.dnp &&
                     std::count_if(board.footprints.begin(), board.footprints.end(),
                                   [&](const auto& f) { return f.reference == part.reference; }) == 1,
                 "missing or different component " + part.reference);
    auto expected = pins(part);
    for (const auto& pad : fp->pads) {
        auto entry = expected.extract(pad.pad_number);
        require_room(entry && entry.mapped() == pad.net_name, "wrong pad binding " + part.reference);
    }
    require_room(expected.empty(), "missing pad " + part.reference);
    return *fp;
}

void check_placement(const KiCadPcb& board, const RoomChannel& channel) {
    channel.room.scope();
    const auto members = references(channel);
    for (const auto& fp : board.footprints) {
        if (channel.room.contains(fp.position_um))
            require_room(std::any_of(members.begin(), members.end(),
                                     [&](const auto& member) { return member.second == fp.reference; }),
                         "unexpected component in room");
    }
    for (const auto& [role, part] : channel.parts) {
        const auto& fp = footprint(board, part);
        require_room(channel.room.contains(fp.position_um), "component outside room");
        for (const auto& pad : fp.pads)
            require_room(channel.room.contains(pad.copper_shape_world()), "pad outside room");
    }
}

using Copper = std::map<size_t, std::string>;

// A cut through a copper item makes ownership ambiguous. Reject the whole edit.
Copper copper(const KiCadPcb& board, const BoardRoom* room = nullptr) {
    Copper items;
    const auto area = room ? Shape::polygon(room->boundary_um) : Shape{};
    auto add = [&](const auto& item, const Shape& shape) {
        if (room && dist_shape_shape(area, shape) > kZeroGap) return;
        require_room(!room || room->contains(item), "copper crosses room boundary");
        items.emplace(item.top_level_index, item.net_name);
    };
    for (const auto& track : board.segments)
        add(track, Shape::capsule(track.start_um, track.end_um, track.width_um / 2));
    for (const auto& via : board.vias)
        add(via, Shape::circle(via.position_um, via.size_um / 2));
    for (const auto& arc : board.arcs) {
        if (room && arc.distance_to_shape_um(area) > arc.width_um / 2 + kZeroGap) continue;
        require_room(!room || room->contains(arc), "arc crosses room boundary");
        items.emplace(arc.top_level_index, arc.net_name);
    }
    for (const auto& zone : board.zones) {
        if (zone.is_keepout && room) continue;
        const auto& node = board.root.items.at(zone.top_level_index);
        require_room(!zone.is_keepout && !zone.layers.empty() && zone.outline_um.size() >= 3 &&
                         node.find_all("polygon").size() == 1 + zone.cutouts_um.size() &&
                         node.find_all("filled_polygon").size() == zone.filled_polygons.size(),
                     "invalid pour");
        add(zone, zone.area());
    }
    return items;
}

std::string decimal(double value) {
    char buf[64];
    auto end = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::fixed, 6);
    require_room(std::isfinite(value) && end.ec == std::errc{}, "invalid board coordinate");
    return {buf, end.ptr};
}

// Patch the native records. Keep pad stacks, thermal settings and all polygon rings.
struct Transfer {
    const KiCadPcb& board;
    const RoomNames& nets;
    RoomTransform transform;
    std::string scope;

    std::string record(size_t index, const KiCadFootprint* pose = nullptr, const std::string& ref = {}) const {
        const auto& root = board.root.items.at(index);
        auto text = board.raw_text.substr(root.byte_start, root.byte_end - root.byte_start);
        const bool clone = !scope.empty();
        auto replace = [&](const KiCadSExpr& node, const std::string& value) {
            text.replace(node.byte_start - root.byte_start, node.byte_end - node.byte_start, value);
        };
        const auto* placed = pose && !clone ? board.find_footprint(ref) : nullptr;
        const double delta = (placed ? pose->rotation_deg - placed->rotation_deg : 0) - 90.0 * transform.quarter_turns;
        auto visit = [&](auto& self, const KiCadSExpr& parent) -> void {
            for (auto it = parent.items.rbegin(); it != parent.items.rend(); ++it) {
                const auto& node = *it;
                if (!node.is_list) continue;
                const auto& key = node.head();
                if (key == "uuid" && clone) {
                    replace(node.items.at(1), quote_kicad_string(deterministic_schematic_uuid(
                                                  scope, std::to_string(index) + "/" + node.atom_at(1))));
                } else if (key == "net" && clone) {
                    const auto& name = node.atom_at(1);
                    require_room(node.size() == 2 && nets.contains(name), "unknown copper net " + name);
                    replace(node.items.at(1), quote_kicad_string(nets.at(name)));
                } else if (key == "property" && node.atom_at(1) == "Reference" && clone) {
                    self(self, node);
                    replace(node.items.at(2), quote_kicad_string(ref));
                } else if (key == "at" && pose && (&parent == &root || parent.head() == "pad")) {
                    const auto angle = &parent == &root ? pose->rotation_deg - 90 * transform.quarter_turns
                                                        : (node.size() > 3 ? node.number_at(3) : 0) + delta;
                    const auto p = &parent == &root ? transform.apply(pose->position_um)
                                                    : Vec2{node.number_at(1) * 1000, node.number_at(2) * 1000};
                    replace(node,
                            "(at " + decimal(p.x / 1000) + " " + decimal(p.y / 1000) + " " + decimal(angle) + ")");
                } else if (!pose && (key == "xy" || (&parent == &root && (key == "start" || key == "end" ||
                                                                          key == "mid" || key == "at")))) {
                    auto p = transform.apply({node.number_at(1) * 1000, node.number_at(2) * 1000});
                    replace(node, "(" + key + " " + decimal(p.x / 1000) + " " + decimal(p.y / 1000) + ")");
                } else {
                    self(self, node);
                }
            }
        };
        visit(visit, root);
        return text;
    }

    void append(KiCadEditSet& edits, const Copper& items) const {
        for (const auto& [index, name] : items) {
            require_room(nets.contains(name), "missing copper mapping " + name);
            edits.append_raw_elements.push_back(record(index));
        }
    }
};

void check_pad_layout(const KiCadFootprint& source, const KiCadFootprint& target) {
    require_room(!target.locked && source.layer == target.layer, "locked target or different board side");
    for (const auto& a : source.pads) {
        auto it = std::find_if(target.pads.begin(), target.pads.end(),
                               [&](const auto& b) { return a.pad_number == b.pad_number; });
        require_room(
            it != target.pads.end() && a.pad_shape == it->pad_shape && a.pad_type == it->pad_type && !it->locked &&
                a.copper_layers == it->copper_layers && a.roundrect_rratio == it->roundrect_rratio &&
                norm(a.drill_size_um - it->drill_size_um) <= kZeroGap &&
                norm(a.drill_offset_um - it->drill_offset_um) <= kZeroGap &&
                norm(a.size_um - it->size_um) <= kZeroGap &&
                norm(a.local_position_um - it->local_position_um) <= kZeroGap &&
                std::abs(std::remainder(a.rotation_deg - source.rotation_deg - (it->rotation_deg - target.rotation_deg),
                                        360.)) <= kZeroGap,
            "different pad layout");
    }
}

// Compare the filled copper after KiCad has applied the destination rules.
// The first vertex of a closed ring can change when KiCad writes it.
auto fills(const KiCadZone& zone, RoomTransform transform) {
    std::multiset<std::tuple<std::string, bool, std::vector<exact::Point>>> result;
    for (const auto& polygon : zone.filled_polygons) {
        std::vector<exact::Point> ring;
        for (auto p : polygon.pts_um) {
            auto q = transform.apply(p);
            ring.push_back({std::llround(q.x * 1000), std::llround(q.y * 1000)});
        }
        std::rotate(ring.begin(), std::min_element(ring.begin(), ring.end()), ring.end());
        result.emplace(polygon.layer, polygon.is_island, std::move(ring));
    }
    return result;
}

void check_pours(const KiCadPcb& source, const KiCadPcb& result, const Copper& items, const RoomNames& nets,
                 RoomTransform transform, const std::string& scope) {
    for (const auto& zone : source.zones) {
        if (!items.contains(zone.top_level_index)) continue;
        const auto id = deterministic_schematic_uuid(scope, std::to_string(zone.top_level_index) + "/" + zone.uuid);
        auto it = std::find_if(result.zones.begin(), result.zones.end(), [&](const auto& z) { return z.uuid == id; });
        require_room(it != result.zones.end() && it->net_name == nets.at(zone.net_name) &&
                         !zone.filled_polygons.empty() && fills(zone, transform) == fills(*it, {}),
                     "different filled copper in " + scope);
    }
}

void check_count(const KiCadPcb& before, const KiCadPcb& after, size_t added) {
    auto count = [](const KiCadPcb& pcb) {
        return pcb.segments.size() + pcb.arcs.size() + pcb.vias.size() + pcb.zones.size();
    };
    require_room(count(after) == count(before) + added, "incomplete copper transfer");
}
} // namespace

RoomCommand copy_room_formats(const ZoneRefillInput& input, const RoomChannel& source,
                              const std::vector<CircuitTarget>& targets, const ZoneRefillRunner& runner) {
    const auto board = read_kicad_pcb(input.board);
    require_room(board.uses_named_nets && !targets.empty() && !source.parts.empty(), "invalid room copy");
    check_placement(board, source);
    const auto items = copper(board, &source.room);
    require_room(!items.empty(), "no source copper");
    KiCadEditSet edits;
    std::set<std::string> rooms, refs, nets, names;
    std::set<int> indices;
    auto claim = [&](const RoomChannel& c) {
        require_room(rooms.insert(c.room.binding).second && names.insert(c.room.name).second &&
                         indices.insert(c.slice.channel_index).second,
                     "duplicate channel");
        for (const auto& [role, part] : c.parts)
            require_room(refs.insert(part.reference).second, "duplicate component");
        for (const auto& [role, name] : c.nets)
            require_room(c.shared.contains(role) || nets.insert(name).second, "channels share a local net");
    };
    claim(source);
    for (const auto& [channel, transform] : targets) {
        channel.room.scope();
        check_roles(source, channel);
        claim(channel);
        require_room(copper(board, &channel.room).empty(), "target already has copper");
        const auto map = bijection(source.nets, channel.nets);
        for (const auto& [role, part] : source.parts) {
            const auto& fp = footprint(board, part);
            const auto& target = footprint(board, channel.parts.at(role));
            check_pad_layout(fp, target);
            edits.replace_top_level_raw.emplace_back(
                target.top_level_index,
                Transfer{board, map, transform, {}}.record(target.top_level_index, &fp, target.reference));
        }
        Transfer{board, map, transform, channel.room.binding}.append(edits, items);
    }
    auto staged = input;
    staged.board = board.write_with_edits(edits);
    const auto result = read_kicad_pcb(staged.board);
    check_count(board, result, items.size() * targets.size());
    for (const auto& target : targets) {
        check_placement(result, target.channel);
        require_room(copper(result, &target.channel.room).size() == items.size(), "incomplete target room");
    }
    auto checked = verified(staged, runner);
    const auto final_board = read_kicad_pcb(checked);
    for (const auto& target : targets) {
        auto map = bijection(source.nets, target.channel.nets);
        check_pours(final_board, final_board, items, map, target.transform, target.channel.room.binding);
    }
    return {input.board, std::move(checked)};
}

RoomCommand copy_room_formats(const ZoneRefillInput& input, const std::vector<RoomChannel>& channels,
                              size_t source_index, const ZoneRefillRunner& runner) {
    require_room(source_index < channels.size(), "missing source channel");
    const auto& source = channels[source_index];
    source.room.scope();
    std::vector<CircuitTarget> targets;
    for (const auto& channel : channels) {
        if (&channel == &source) continue;
        channel.room.scope();
        auto offset = channel.room.boundary_um.front() - source.room.boundary_um.front();
        targets.push_back({channel, {offset, 0}});
    }
    return copy_room_formats(input, source, targets, runner);
}

namespace {
RoomNames pin_contract(const std::string& schematic, const KiCadPcb& board, bool standalone) {
    const std::string file = "snippet.kicad_sch";
    const auto netlist = extract_schematic_netlist_memory(file, {{file, schematic}});
    require_room(board.uses_named_nets && !netlist.components.empty() &&
                     (!standalone || board.footprints.size() == netlist.components.size()),
                 "incomplete snippet");
    RoomNames result;
    for (const auto& part : netlist.components) {
        footprint(board, part);
        for (const auto& pin : part.pins)
            require_room(result.emplace(part.reference + "." + pin.number, pin.net_name).second, "duplicate pin");
    }
    return result;
}
} // namespace

void save_design_snippet(const std::filesystem::path& file, const std::string& schematic, const ZoneRefillInput& input,
                         const ZoneRefillRunner& runner) {
    const auto board = read_kicad_pcb(input.board);
    DesignSnippet s;
    s.schematic = schematic;
    s.pin_nets = pin_contract(schematic, board, true);
    copper(board);
    s.pcb = verified(input, runner);
    Box bounds;
    for (const auto& fp : board.footprints) {
        bounds.add(fp.position_um);
        for (const auto& pad : fp.pads)
            bounds.add(pad.copper_shape_world().bbox());
    }
    for (const auto& track : board.segments)
        bounds.add(Shape::capsule(track.start_um, track.end_um, track.width_um / 2).bbox());
    for (const auto& arc : board.arcs)
        for (const auto& chord : arc.chords(true))
            bounds.add(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2).bbox());
    for (const auto& via : board.vias)
        bounds.add(Shape::circle(via.position_um, via.size_um / 2).bbox());
    for (const auto& zone : board.zones)
        bounds.add(zone.area().bbox());
    s.room = {"Snippet", "Snippet", Shape::rect(bounds.x0, bounds.y0, bounds.x1, bounds.y1).pts};
    auto bytes = archive_snippet(s);
    unpack(bytes, nullptr);
    std::string error;
    if (!write_file_atomic(file, bytes, &error)) throw std::runtime_error(error);
}

SnippetPaste paste_design_snippet(const std::filesystem::path& file, const ZoneRefillInput& destination,
                                  const RoomNames& refs, const RoomNames& nets, RoomTransform transform,
                                  const ZoneRefillRunner& runner) {
    std::ifstream stream(file, std::ios::binary);
    require_room(stream.good(), "cannot open snippet");
    const auto snippet = unpack(std::string(std::istreambuf_iterator<char>(stream), {}), nullptr);
    const auto source = read_kicad_pcb(snippet.pcb);
    const auto board = read_kicad_pcb(destination.board);
    require_room(board.uses_named_nets && board.copper_layer_names() == source.copper_layer_names() &&
                     pin_contract(snippet.schematic, source, true) == snippet.pin_nets,
                 "incompatible snippet");
    RoomNames source_refs, source_nets;
    for (const auto& fp : source.footprints)
        source_refs.emplace(fp.reference, fp.reference);
    for (const auto& [pin, net] : snippet.pin_nets)
        source_nets.emplace(net, net);
    bijection(source_refs, refs);
    bijection(source_nets, nets);

    SchematicEditSpec sheet;
    for (const auto& [old_ref, new_ref] : refs) {
        require_room(!board.find_footprint(new_ref), "reference already in use");
        auto& update = sheet.update_symbols.emplace_back();
        update.target_reference = old_ref;
        update.reference = new_ref;
    }
    for (const auto& [old_net, new_net] : nets)
        if (old_net != new_net) sheet.rename_nets.push_back({old_net, new_net});
    auto schematic = apply_schematic_edits(snippet.schematic, sheet).updated_text;
    Transfer transfer{source, nets, transform, input_sha256(schematic)};
    KiCadEditSet edits;
    for (const auto& fp : source.footprints)
        edits.append_raw_elements.push_back(transfer.record(fp.top_level_index, &fp, refs.at(fp.reference)));
    const auto items = copper(source);
    transfer.append(edits, items);
    auto staged = destination;
    staged.board = board.write_with_edits(edits);
    auto result = read_kicad_pcb(staged.board);
    check_count(board, result, items.size());
    pin_contract(schematic, result, false);
    auto checked = verified(staged, runner);
    check_pours(source, read_kicad_pcb(checked), items, nets, transform, transfer.scope);
    return {schematic, {destination.board, std::move(checked)}};
}

} // namespace kr
