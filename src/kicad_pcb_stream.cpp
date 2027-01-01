// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad_pcb_stream.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <utility>

namespace kr {
namespace {

// Store a list immediately before its children. The index after the subtree
// gives the next sibling. The board limit permits a 32-bit index.
struct Node {
    std::size_t begin, end;
    std::uint32_t next;
    int line;
};

struct Position {
    std::size_t offset = 0;
    int line = 0;
};

// A cursor is valid only inside the parser callback. It never leaves this file.
struct Cursor {
    std::string_view text;
    const Node* node;
    explicit operator bool() const { return node != nullptr; }
    bool list() const { return node && text[node->begin] == '('; }
    bool quoted() const { return node && text[node->begin] == '"'; }
    Position position() const { return {node->begin, node->line}; }

    Cursor first() const { return {text, list() && node->next > 1 ? node + 1 : nullptr}; }
    Cursor next(Cursor parent) const {
        const Node* after = node + node->next;
        return {text, after < parent.node + parent.node->next ? after : nullptr};
    }
    Cursor child(int index) const {
        Cursor c = first();
        while (c && index-- > 0) c = c.next(*this);
        return c;
    }
    std::string atom() const {
        if (!node || list()) return {};
        auto s = text.substr(node->begin, node->end - node->begin);
        if (!quoted()) return std::string(s);
        s.remove_prefix(1);
        s.remove_suffix(1);
        std::string value;
        while (!s.empty()) {
            char c = s.front();
            s.remove_prefix(1);
            if (c == '\\') {
                c = s.front();
                s.remove_prefix(1);
                if (c == 'n') c = '\n';
                else if (c == 'r') c = '\r';
                else if (c == 't') c = '\t';
            }
            value += c;
        }
        return value;
    }
    std::string head() const { return first().atom(); }
    Cursor find(std::string_view key) const {
        for (auto c = first(); c; c = c.next(*this))
            if (c.list() && c.head() == key) return c;
        return {text, nullptr};
    }
    std::string field(std::string_view key) const { return find(key).child(1).atom(); }
    std::string required(int i) const {
        auto c = child(i);
        if (c.list())
            throw ParseError("'" + head() + "' item " + std::to_string(i) + " should be an atom", c.node->line);
        return c.atom();
    }
    double number(int i = 1) const {
        auto s = required(i);
        double value = 0;
        if (!parse_number(s, value))
            throw ParseError("'" + head() + "' expected a number, got '" + s + "'", child(i).node->line);
        return value;
    }
    double length(std::string_view key) const {
        auto c = find(key);
        return c.child(1) ? c.number() * 1000.0 : 0;
    }
    Vec2 point() const {
        return child(2) ? Vec2{number() * 1000.0, number(2) * 1000.0} : Vec2{};
    }
};

class Reader {
    std::string_view text;
    std::vector<Node> nodes;
    std::size_t limit, left = 0, pos = 0;
    int line = 1;

    static bool space(char c) { return std::string_view(" \t\r\n\f\v").find(c) != std::string_view::npos; }
    void skip() {
        while (pos < text.size()) {
            if (space(text[pos])) {
                if (text[pos++] == '\n') ++line;
            } else if (text[pos] == '#') {
                while (pos < text.size() && text[pos] != '\n') ++pos;
            } else break;
        }
    }
    bool more(int opening) {
        skip();
        if (pos == text.size())
            throw ParseError("unterminated list opened on line " + std::to_string(opening), line);
        if (text[pos] != ')') return true;
        ++pos;
        return false;
    }
    void parse(int depth) {
        if (left == 0)
            throw ParseError("input.limit: more than " + std::to_string(limit) +
                             " records in a KiCad file of " + std::to_string(text.size()) + " bytes", line);
        --left;
        const auto index = nodes.size();
        const int opening = line;
        nodes.push_back({pos, 0, 1, line});
        if (text[pos] == '(') {
            if (depth > 512) throw ParseError("KiCad S-expression nesting too deep", line);
            ++pos;
            while (more(opening)) parse(depth + 1);
        } else if (text[pos] == '"') {
            ++pos;
            while (pos < text.size() && text[pos] != '"') {
                char c = text[pos++];
                if (c == '\\') {
                    if (pos == text.size()) throw ParseError("unterminated escape sequence", line);
                    ++pos;
                } else if (c == '\n') ++line;
            }
            if (pos == text.size()) throw ParseError("unterminated quoted string", opening);
            ++pos;
        } else {
            while (pos < text.size() && !space(text[pos]) && text[pos] != '(' && text[pos] != ')') ++pos;
        }
        nodes[index].end = pos;
        nodes[index].next = static_cast<std::uint32_t>(nodes.size() - index);
    }
    Cursor record() {
        nodes.clear();
        parse(2);
        return {text, nodes.data()};
    }

public:
    explicit Reader(std::string_view input) : text(input), limit(kicad_record_limit(text.size())) {
        const auto nul = text.find('\0');
        if (nul != text.npos)
            throw ParseError("unexpected NUL byte in KiCad S-expression",
                             1 + static_cast<int>(std::count(text.begin(), text.begin() + nul, '\n')));
    }
    std::size_t capacity() const { return nodes.capacity(); }
    Cursor revisit(Position p) {
        pos = p.offset;
        line = p.line;
        left = limit;
        return record();
    }
    int scan(const auto& visit) {
        pos = 0;
        line = 1;
        left = limit;
        skip();
        if (pos == text.size()) throw ParseError("empty KiCad S-expression input", line);
        if (text[pos++] != '(') throw ParseError("expected '(' at start of KiCad S-expression", line);
        const int opening = line;
        std::string head;
        std::size_t index = 0;
        while (more(opening)) {
            auto item = record();
            if (index == 0) head = item.atom();
            else visit(item, index);
            ++index;
        }
        skip();
        if (pos < text.size()) throw ParseError("unexpected trailing data after KiCad S-expression", line);
        if (head != "kicad_pcb")
            throw ParseError("expected top-level (kicad_pcb ...), got '(" + head + "...)'", opening);
        return opening;
    }
};

void check_version(Cursor field, UnknownBoardToken policy) {
    auto value = field.child(1);
    const int line = field.node->line;
    if (!value || value.list() || value.quoted() || field.child(2))
        throw ParseError("invalid board version", line);
    const auto text = value.atom();
    int version = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, version);
    if (result.ptr != end || result.ec == std::errc::invalid_argument || version < 0)
        throw ParseError("invalid board version '" + text + "'", line);
    if (result.ec == std::errc{} && detail::preview_version(version, policy)) return;
    if (result.ec == std::errc::result_out_of_range || version > kMaxSupportedKiCadPcbVersion) {
        const auto prefix = version == kKiCad1099NightlyBoardVersion ? "KiCad 10.99 nightly or 11.0.0-rc1; " : "";
        throw ParseError("unsupported board version " + text + " (" + prefix + "maximum " +
                         std::to_string(kMaxSupportedKiCadPcbVersion) +
                         "); convert the file with kicad-cli pcb downgrade", line);
    }
}

bool known(std::string_view kind) {
    static constexpr std::string_view records[] = {
        "version", "generator", "generator_version", "host", "general", "paper", "page", "title_block",
        "layers", "setup", "property", "net", "net_class", "footprint", "module", "segment", "arc",
        "via", "zone", "group", "gr_line", "gr_rect", "gr_circle", "gr_arc", "gr_poly", "gr_curve",
        "gr_text", "gr_text_box", "dimension", "target", "image", "table", "generated", "variants",
        "embedded_fonts", "embedded_files",
    };
    return std::find(std::begin(records), std::end(records), kind) != std::end(records);
}

using Layers = std::vector<std::string>;

Layers copper_layers(Cursor layers) {
    KiCadPcb board;
    for (auto c = layers.child(1); c; c = c.next(layers)) {
        if (!c.child(2)) continue;
        KiCadLayer layer;
        layer.id = static_cast<int>(std::llround(c.number(0)));
        layer.canonical_name = c.required(1);
        layer.raw_type = c.required(2);
        const auto& name = layer.canonical_name;
        layer.is_copper = name.ends_with(".Cu") && name != "F&B.Cu" && name.find_first_of("*?") == name.npos;
        board.layers.push_back(std::move(layer));
    }
    return board.copper_layer_names();
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void check_stackup(Cursor stack, const Layers& copper) {
    for (auto c = stack.child(1); c; c = c.next(stack)) {
        if (c.head() != "layer" || !c.child(1)) continue;
        const auto name = c.required(1);
        const auto type = lower(c.field("type"));
        if (type == "copper" || std::find(copper.begin(), copper.end(), name) != copper.end()) {
            c.length("thickness");
        } else if (type.find("mask") != type.npos || name == "F.Mask" || name == "B.Mask") {
            c.length("thickness");
            c.length("epsilon_r");
            c.length("loss_tangent");
        } else if (type == "core" || type == "prepreg" || type == "dielectric" ||
                   lower(name).starts_with("dielectric")) {
            for (auto sub = c.child(2); sub; sub = sub.next(c)) {
                const auto key = sub.head();
                if (sub.child(1) && (key == "thickness" || key == "epsilon_r" || key == "loss_tangent"))
                    sub.number();
            }
        }
    }
}

struct Nets {
    std::map<int, std::string> names;
    std::map<std::string, int> ids;
    std::int64_t next = 1;
    int root_line = 1;

    void add(int id, const std::string& name) {
        names[id] = name;
        if (!name.empty()) ids[name] = id;
        next = std::max(next, std::int64_t{id} + 1);
    }
    void resolve(Cursor item, auto& object, bool zone = false) {
        auto net = item.find("net");
        auto key = net.child(1);
        auto& id = object.net_id;
        auto& name = object.net_name;
        double n = 0;
        if (key && !key.list()) {
            if (!key.quoted() && parse_number(key.atom(), n)) {
                id = static_cast<int>(std::llround(n));
                auto label = net.child(2);
                if (label && !label.list()) name = label.atom();
                else if (auto it = names.find(id); it != names.end()) name = it->second;
            } else {
                name = key.atom();
                if (auto it = ids.find(name); it != ids.end()) id = it->second;
            }
        }
        if (zone && name.empty()) name = item.field("net_name");
        if (name.empty()) return;
        if (auto it = ids.find(name); it != ids.end()) {
            if (id < 0) id = it->second;
            return;
        }
        if (id < 0) {
            if (next > std::numeric_limits<int>::max()) throw ParseError("net id space exhausted", root_line);
            id = static_cast<int>(next);
        }
        add(id, name);
    }
};

struct Tables {
    Nets nets;
    Layers copper;
};

// The full reader checks syntax, the root, versions, tokens and board data in
// this order. Save byte positions for the few records that need a later check.
Tables inspect(Reader& reader, UnknownBoardToken policy) {
    Tables tables;
    Position version, general, layers, setup, bad;
    int duplicate = 0;
    tables.nets.root_line = reader.scan([&](Cursor c, std::size_t) {
        auto key = c.head();
        if (key == "version") {
            if (!version.line) version = c.position();
            else if (!duplicate) duplicate = c.node->line;
        }
        if (!bad.line && (key.empty() || c.first().quoted() ||
                          (policy != UnknownBoardToken::Preserve && !known(key) &&
                           !(policy == UnknownBoardToken::Preview && detail::preview_record(key)))))
            bad = c.position();
        if (key == "general" && !general.line) general = c.position();
        if (key == "layers" && !layers.line) layers = c.position();
        if (key == "setup" && !setup.line) setup = c.position();
        if (key == "net" && c.child(2) && !c.child(2).list()) {
            double id = 0;
            if (parse_number(c.child(1).atom(), id))
                tables.nets.add(static_cast<int>(std::llround(id)), c.child(2).atom());
        }
    });
    if (duplicate) throw ParseError("duplicate board version", duplicate);
    if (version.line) check_version(reader.revisit(version), policy);
    if (bad.line) {
        auto c = reader.revisit(bad);
        if (c.head().empty() || c.first().quoted())
            throw ParseError("invalid board token '" + (c.list() ? c.head() : c.atom()) + "'", bad.line);
        throw ParseError("unknown board token '" + c.head() + "'", bad.line);
    }
    if (general.line) reader.revisit(general).length("thickness");
    if (layers.line) tables.copper = copper_layers(reader.revisit(layers));
    if (setup.line) check_stackup(reader.revisit(setup).find("stackup"), tables.copper);
    return tables;
}

void expand(Cursor layers, const Layers& copper, Layers& result) {
    auto add = [&](const std::string& name) {
        if (std::find(result.begin(), result.end(), name) == result.end()) result.push_back(name);
    };
    for (auto c = layers.child(1); c; c = c.next(layers)) {
        const auto key = c.atom();
        if (key == "F&B.Cu" || key.find_first_of("*?") != key.npos) {
            for (const auto& layer : copper) {
                const bool outer = layer == "F.Cu" || layer == "B.Cu";
                if (key == "F&B.Cu" ? outer : key == "*In.Cu" ? !outer : glob_match(key, layer)) add(layer);
            }
        } else if (key.ends_with(".Cu")) add(key);
    }
}

Layers span(const Layers& copper, const std::string& start, const std::string& end) {
    auto a = std::find(copper.begin(), copper.end(), start);
    auto b = std::find(copper.begin(), copper.end(), end);
    if (a != copper.end() && b != copper.end()) return Layers(std::min(a, b), std::max(a, b) + 1);
    Layers result;
    if (!start.empty()) result.push_back(start);
    if (!end.empty() && start != end) result.push_back(end);
    return result;
}

std::string uuid(Cursor c) {
    auto id = c.find("uuid").child(1);
    return id && !id.list() ? id.atom() : c.field("tstamp");
}

Vec2 rotate_pad(Vec2 p, double degrees) {
    double angle = std::fmod(degrees, 360.0);
    if (angle < 0) angle += 360;
    if (angle < 1e-9 || 360 - angle < 1e-9) return p;
    if (std::abs(angle - 90) < 1e-9) return {p.y, -p.x};
    if (std::abs(angle - 180) < 1e-9) return {-p.x, -p.y};
    if (std::abs(angle - 270) < 1e-9) return {-p.y, p.x};
    const double rad = degrees * (std::numbers::pi / 180.0);
    const double c = std::cos(rad), s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

bool flag(Cursor item, std::string_view key) {
    for (auto c = item.child(1); c; c = c.next(item)) {
        if (!c.quoted() && c.atom() == key) return true;
        if (c.head() != key) continue;
        auto value = c.child(1);
        auto s = value.atom();
        if (!value || s == "yes" || s == "true") return true;
        if (s == "no" || s == "false") return false;
    }
    return false;
}

void footprint(Cursor item, KiCadFootprint& fp, Nets& nets, const Layers& copper) {
    fp.library_id = item.child(1).atom();
    fp.layer = item.field("layer");
    auto at = item.find("at");
    fp.position_um = at.point();
    double angle = 0;
    if (parse_number(at.child(3).atom(), angle)) fp.rotation_deg = angle;
    for (auto type : {"property", "fp_text"}) {
        for (auto c = item.child(1); c; c = c.next(item)) {
            if (c.head() != type) continue;
            const auto key = c.child(1).atom();
            const bool property = c.head() == "property";
            if (fp.reference.empty() && key == (property ? "Reference" : "reference"))
                fp.reference = c.child(2).atom();
            if (fp.value.empty() && key == (property ? "Value" : "value")) fp.value = c.child(2).atom();
        }
    }
    for (auto c = item.child(1); c; c = c.next(item)) {
        if (c.head() != "pad" || !c.child(3)) continue;
        auto& pad = fp.pads.emplace_back();
        pad.footprint_ref = fp.reference;
        pad.pad_number = c.required(1);
        pad.pad_type = c.required(2);
        pad.pad_shape = c.required(3);
        pad.byte_start = c.node->begin;
        pad.byte_end = c.node->end;
        pad.uuid = uuid(c);
        pad.locked = flag(c, "locked");
        auto local = c.find("at");
        pad.local_position_um = local.point();
        if (parse_number(local.child(3).atom(), angle)) pad.rotation_deg = angle;
        pad.position_um = fp.position_um + rotate_pad(pad.local_position_um, fp.rotation_deg);
        pad.size_um = c.find("size").point();
        double ratio = 0;
        if (parse_number(c.field("roundrect_rratio"), ratio) && ratio >= 0) pad.roundrect_rratio = ratio;
        auto drill = c.find("drill");
        int count = 0;
        for (auto d = drill.child(1); d; d = d.next(drill)) {
            double mm = 0;
            if (d.atom() == "oval") pad.drill_is_oval = true;
            if (!parse_number(d.atom(), mm)) continue;
            if (++count == 1) {
                pad.drill_um = mm * 1000;
                pad.drill_size_um = {pad.drill_um, pad.drill_um};
            } else if (count == 2) pad.drill_size_um.y = mm * 1000;
        }
        pad.drill_offset_um = drill.find("offset").point();
        auto layers = c.find("layers");
        pad.has_layer_list = static_cast<bool>(layers);
        expand(layers, copper, pad.copper_layers);
        nets.resolve(c, pad);
        for (auto key : {"die_length", "die_delay"}) {
            auto field = c.find(key);
            if (field.child(1)) field.number();
        }
    }
}

void via_geometry(Cursor item, KiCadVia& via, const Layers& copper) {
    for (auto c = item.child(1); c; c = c.next(item)) {
        auto type = c.atom();
        if (type == "blind" || type == "buried" || type == "micro") via.via_type = type;
    }
    via.position_um = item.find("at").point();
    via.size_um = item.length("size");
    via.drill_um = item.length("drill");
    auto layers = item.find("layers");
    if (layers.child(2)) {
        via.start_layer = layers.required(1);
        via.end_layer = layers.required(2);
        via.span_layers = span(copper, via.start_layer, via.end_layer);
    }
    for (auto op = item.child(1); op; op = op.next(item)) {
        const auto key = op.head();
        if (key != "backdrill" && key != "tertiary_drill") continue;
        // A drill record has at most nine nodes. Bound the temporary tree.
        if (op.node->next > 9) throw std::invalid_argument("unsupported or duplicate via drill operation");
        via.read_drill(parse_kicad_sexpr(op.text.substr(op.node->begin, op.node->end - op.node->begin)));
    }
    if (!via.backdrill_start_layer.empty() || via.has_tertiary_drill()) via.apply_drill_span(copper);
}

void rings(Cursor item, KiCadZone& zone) {
    bool outline = true;
    for (auto polygon = item.child(1); polygon; polygon = polygon.next(item)) {
        if (polygon.head() != "polygon") continue;
        auto pts = polygon.find("pts");
        bool have_point = false;
        std::vector<Vec2> ring;
        for (auto pt = pts.child(1); pt; pt = pt.next(pts)) {
            auto key = pt.head();
            if (key != "xy" && key != "arc") continue;
            have_point = true;
            auto checked = [&](Cursor p) {
                if (!p.child(2)) throw ParseError("incomplete point in a KiCad zone polygon", pt.node->line);
                return p.point();
            };
            if (key == "xy") {
                if (!outline || pt.child(2)) ring.push_back(checked(pt));
            } else {
                if (outline && (!pt.find("start") || !pt.find("mid") || !pt.find("end"))) continue;
                KiCadArc arc;
                arc.start_um = checked(pt.find("start"));
                arc.mid_um = checked(pt.find("mid"));
                arc.end_um = checked(pt.find("end"));
                if (!outline || ring.empty() || norm(ring.back() - arc.start_um) > kZeroGap)
                    ring.push_back(arc.start_um);
                for (const auto& chord : arc.chords()) ring.push_back(chord.end_um);
            }
        }
        if (!have_point) continue;
        if (outline) zone.outline_um = std::move(ring);
        else if (ring.size() >= 3) zone.cutouts_um.push_back(std::move(ring));
        outline = false;
    }
}

void zone_geometry(Cursor item, KiCadZone& zone, const Layers& copper) {
    zone.name = item.field("name");
    zone.is_keepout = static_cast<bool>(item.find("keepout"));
    auto layer = item.find("layer");
    if (layer.child(1) && !layer.child(1).list()) {
        expand(layer, copper, zone.layers);
        if (zone.layers.empty()) zone.layers.push_back(layer.child(1).atom());
    }
    expand(item.find("layers"), copper, zone.layers);
    rings(item, zone);
    for (auto c = item.child(1); c; c = c.next(item)) {
        if (c.head() != "filled_polygon") continue;
        KiCadFilledPolygon fill;
        fill.net_name = zone.net_name;
        fill.zone_uuid = zone.uuid;
        auto name = c.find("layer").child(1);
        if (name && !name.list()) fill.layer = name.atom();
        else if (!zone.layers.empty()) fill.layer = zone.layers.front();
        fill.is_island = static_cast<bool>(c.find("island"));
        auto pts = c.find("pts");
        for (auto pt = pts.child(1); pt; pt = pt.next(pts)) {
            if (pt.head() != "xy" || !pt.child(2)) continue;
            fill.pts_um.push_back(pt.point());
            fill.bbox_um.add(fill.pts_um.back());
        }
        if (fill.pts_um.size() >= 3) zone.filled_polygons.push_back(std::move(fill));
    }
}

std::size_t layer_bytes(const Layers& layers) {
    auto bytes = layers.size() * sizeof(std::string);
    for (const auto& name : layers) bytes += name.size();
    return bytes;
}

std::size_t extract(Cursor item, KiCadDisplayRecord& record, Nets& nets, const Layers& copper) {
    auto locate = [&](auto& object) {
        object.top_level_index = record.top_level_index;
        object.byte_start = record.byte_start;
        object.byte_end = record.byte_end;
        object.uuid = uuid(item);
    };
    const auto& kind = record.kind;
    if (kind == "footprint" || kind == "module") {
        auto& fp = record.geometry.emplace<KiCadFootprint>();
        locate(fp);
        fp.locked = flag(item, "locked");
        footprint(item, fp, nets, copper);
        auto bytes = sizeof(fp) + fp.uuid.size() + fp.reference.size() + fp.library_id.size() +
                     fp.value.size() + fp.layer.size();
        for (const auto& p : fp.pads)
            bytes += sizeof(p) + p.footprint_ref.size() + p.uuid.size() + p.pad_number.size() +
                     p.pad_type.size() + p.pad_shape.size() + p.net_name.size() + layer_bytes(p.copper_layers);
        return bytes;
    }
    if (kind == "segment" || kind == "arc") {
        KiCadArc track;
        locate(track);
        auto start = item.find("start"), end = item.find("end");
        track.start_um = start.point();
        track.end_um = end.point();
        track.width_um = item.length("width");
        track.layer = item.field("layer");
        track.locked = flag(item, "locked");
        nets.resolve(item, track);
        auto bytes = track.uuid.size() + track.layer.size() + track.net_name.size();
        if (kind == "arc") {
            auto mid = item.find("mid");
            if (!start.child(2) || !mid.child(2) || !end.child(2) || track.layer.empty() || !(track.width_um > 0))
                throw std::invalid_argument("incomplete KiCad copper arc");
            track.mid_um = mid.point();
            record.geometry.emplace<KiCadArc>(std::move(track));
            return bytes + sizeof(KiCadArc);
        }
        record.geometry.emplace<KiCadSegment>(std::move(track));
        return bytes + sizeof(KiCadSegment);
    }
    if (kind == "via") {
        auto& via = record.geometry.emplace<KiCadVia>();
        locate(via);
        via.locked = flag(item, "locked");
        via_geometry(item, via, copper);
        nets.resolve(item, via);
        return sizeof(via) + via.uuid.size() + via.net_name.size() + via.via_type.size() +
               via.start_layer.size() + via.end_layer.size() + layer_bytes(via.span_layers) +
               via.backdrill_start_layer.size() + via.backdrill_end_layer.size() +
               via.tertiary_drill_start_layer.size() + via.tertiary_drill_end_layer.size();
    }
    if (kind == "zone") {
        auto& zone = record.geometry.emplace<KiCadZone>();
        locate(zone);
        nets.resolve(item, zone, true);
        zone_geometry(item, zone, copper);
        auto bytes = sizeof(zone) + zone.name.size() + zone.uuid.size() + zone.net_name.size() +
                     layer_bytes(zone.layers) + zone.outline_um.size() * sizeof(Vec2);
        for (const auto& ring : zone.cutouts_um) bytes += sizeof(ring) + ring.size() * sizeof(Vec2);
        for (const auto& fill : zone.filled_polygons)
            bytes += sizeof(fill) + fill.net_name.size() + fill.zone_uuid.size() + fill.layer.size() +
                     fill.pts_um.size() * sizeof(Vec2);
        return bytes;
    }
    return 0;
}

}  // namespace

KiCadStreamStats visit_kicad_pcb(std::string_view text, const KiCadRecordVisitor& visitor,
                                 UnknownBoardToken policy) {
    Reader reader(text);
    auto tables = inspect(reader, policy);
    // Check geometry before delivery. Start each pass with the explicit net
    // table so that implicit net numbers follow the same order in both passes.
    auto walk = [&](Nets& nets, bool deliver) {
        std::size_t bytes = 0;
        reader.scan([&](Cursor item, std::size_t index) {
            KiCadDisplayRecord record{item.head(), index, item.node->begin, item.node->end, item.node->line, {}, {}};
            if (policy == UnknownBoardToken::Preview) {
                const auto raw = text.substr(record.byte_start, record.byte_end - record.byte_start);
                record.preview = detail::inspect_preview_record(raw, record.byte_start, record.line, index);
            }
            bytes += extract(item, record, nets, tables.copper);
            if (deliver) visitor(std::move(record));
        });
        return bytes;
    };
    if (visitor) {
        Nets check = tables.nets;
        walk(check, false);
    }
    const auto bytes = walk(tables.nets, static_cast<bool>(visitor));
    return {text.size(), reader.capacity(), reader.capacity() * sizeof(Node), bytes};
}

}  // namespace kr
