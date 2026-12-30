// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multichannel_rooms.hpp"
#include "kr/input_sha256.hpp"

#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <stdexcept>

namespace kr {
namespace {
void require_room(bool ok, const std::string &why) {
    if (!ok) throw std::invalid_argument(why);
}

std::string substitute(std::string_view text, const RoomNames &values, std::string_view open = "{") {
    std::string out;
    for (;;) {
        const auto pos = text.find(open);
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
    if (dots == name.npos)
        return spec.shared.contains(name) ? name
                                          : substitute(spec.net_format, {{"net", name}, {"index", std::to_string(i)}});
    const bool bus = name.ends_with(']');
    const std::string suffix = bus ? "]" : "";
    const auto begin = name.find_last_not_of("0123456789", dots - 1);
    require_room(begin != name.npos && (!bus || name[begin] == '['), "invalid net range");
    const auto prefix = name.substr(0, begin + 1);
    const auto rhs = bus ? "" : prefix;
    const auto lhs = prefix + std::to_string(first) + ".." + rhs;
    require_room(name == lhs + std::to_string(last) + suffix || name == lhs + "N" + suffix, "net range mismatch");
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
        require_room(finite_point(a) && norm(a - b) > 0, "invalid room vertex");
        area += cross(a, b);
        for (size_t j = i + 2; j < p.size(); ++j)
            if (i || j + 1 != p.size())
                require_room(!segments_intersect(a, b, p[j], p[(j + 1) % p.size()]), "crossed room");
    }
    require_room(!room.name.empty() && !room.binding.empty() && std::isfinite(area) && area != 0, "invalid room");
}
} // namespace

std::vector<ChannelInstance> compile_channels(const RepeatSheet &sheet) {
    RepeatParser parser{sheet.expression, sheet.count, {}, {}};
    parser.parse();
    require_room(parser.rest.empty(), "trailing repeat input");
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
    return {bijection(from.refs, to.refs), bijection(from.nets, to.nets)};
}

RuleAreaSpec BoardRoom::rule_area() const {
    check_boundary(*this);
    RuleAreaSpec area;
    area.name = name;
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
    std::set<std::string> paths{from.path}, refs;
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

DesignSnippet paste_snippet(std::string_view archive, const RoomNames &parameters, const RoomNames &expected) {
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
        return substitute(str, parameters, "${");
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
    require_room(archive.empty() && !s.schematic.empty() && s.pin_nets == expected, "incompatible pinout");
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
} // namespace kr
