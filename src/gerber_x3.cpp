// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_x3.hpp"

#include "assembly_csv.hpp"
#include "kr/input_sha256.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Text = std::string_view;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument("Gerber X3: " + message);
}

double decimal(Text s) {
    if (s.starts_with('+')) {
        s.remove_prefix(1);
        require(!s.starts_with('-'), "multiple signs");
    }
    double n = 0;
    const auto r = kr::from_chars_double(s.data(), s.data() + s.size(), n, std::chars_format::fixed);
    require(!s.empty() && r.ec == std::errc{} && r.ptr == s.data() + s.size() &&
            std::isfinite(n) && std::abs(n) < 1e10, "invalid decimal '" + std::string(s) + "'");
    return n;
}

int integer(Text s) {
    require(!s.empty() && s.front() != '-', "invalid unsigned integer");
    int n = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    require(r.ec == std::errc{} && r.ptr == s.data() + s.size() && n >= 0, "invalid unsigned integer");
    return n;
}

std::string number(double n) {
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof buf, n, std::chars_format::fixed, 6);
    require(std::isfinite(n) && r.ec == std::errc{}, "number outside output range");
    std::string s(buf, r.ptr);
    while (s.ends_with('0')) s.pop_back();
    if (s.ends_with('.')) s.pop_back();
    return s == "-0" ? "0" : s;
}

std::string escape(Text value) {
    std::string s;
    for (char c : value) {
        const auto b = static_cast<unsigned char>(c);
        require(b != 0, "NUL in attribute");
        if (b < 32 || c == ',' || c == '*' || c == '%' || c == '\\' || b == 127) {
            constexpr char hex[] = "0123456789ABCDEF";
            s += "\\u00";
            s += hex[b >> 4];
            s += hex[b & 15];
        } else s += c;
    }
    return s;
}

Vec2 origin(const KiCadPcb& pcb, const GerberX3Options& opt) {
    if (opt.origin_um) return *opt.origin_um;
    if (const auto* setup = pcb.root.find("setup")) {
        if (const auto* aux = setup->find("aux_axis_origin"))
            return {aux->number_at(1) * 1000, aux->number_at(2) * 1000};
    }
    return {};
}

std::string mount(const KiCadFootprint& fp) {
    bool smd = false;
    for (const auto& pad : fp.pads) {
        if (pad.pad_type == "thru_hole") return "TH";
        if (pad.pad_type == "smd") smd = true;
    }
    return smd ? "SMD" : "Other";
}

struct Source {
    const KiCadFootprint* fp = nullptr;
    AssemblyPart part;
    GerberX3Bom bom;
    std::string library, footprint;
    std::vector<std::vector<Vec2>> rings;
    std::string kind;
};

std::map<std::string, Source> sources(const KiCadPcb& pcb, const GerberX3Options& opt) {
    auto selection = opt.assembly;
    if (selection.project_json.empty()) selection.project_json = "{}";
    selection.exclude_dnp = true;
    const auto assembly = audit_assembly_variant(pcb, selection);
    if (selection.bom_csv && !assembly.findings.empty())
        throw std::invalid_argument("X3 BOM " + assembly.findings.front().reference + ": " +
                                    assembly.findings.front().message);
    const auto geometry = extract_placement_board(pcb);
    std::map<std::size_t, const PlacementPart*> shapes;
    for (const auto& part : geometry.parts) shapes.emplace(part.top_level_index, &part);
    std::map<std::pair<std::size_t, std::string>, const KiCadFootprint*> footprints;
    for (const auto& fp : pcb.footprints)
        require(footprints.emplace(std::pair{fp.top_level_index, fp.uuid}, &fp).second,
                "ambiguous source " + fp.reference);

    std::map<std::string, Source> result;
    for (const auto& part : assembly.parts) {
        const auto& ref = part.reference;
        require(!ref.empty() && !result.contains(ref), "missing or duplicate reference " + ref);
        auto& src = result[ref];
        src.part = part;
        src.fp = footprints.at({part.top_level_index, part.uuid});
        const auto& fp = *src.fp;
        if (fp.dnp && !part.dnp_source.starts_with("variant[")) {
            src.part.dnp = true;
            src.part.in_position_file = false;
        }
        if (!src.part.in_position_file) continue;
        require((fp.layer == "F.Cu" || fp.layer == "B.Cu") && std::isfinite(fp.rotation_deg),
                ref + " has unverified side or rotation");
        if (fp.top_level_index && fp.top_level_index < pcb.root.size()) {
            const auto* at = pcb.root.items[fp.top_level_index].find("at");
            require(at && at->size() >= 3, ref + " missing placement");
            // The general board reader defaults malformed optional angles to zero.
            if (at->size() > 3 && at->atom_at(3) != "unlocked")
                require(std::isfinite(at->number_at(3)), ref + " invalid angle");
        }
        require(!part.package.empty(), ref + " missing footprint");
        const auto sep = part.package.find(':');
        if (sep != std::string::npos) src.library = part.package.substr(0, sep);
        src.footprint = part.package.substr(sep == std::string::npos ? 0 : sep + 1);
        require(!src.footprint.empty(), ref + " missing footprint name");
        if (opt.bom.contains(ref)) src.bom = opt.bom.at(ref);
        if (src.bom.mpn.empty()) src.bom.mpn = part.mpn;
        if (src.bom.mpn.empty() && part.mpn_source == "absent") src.bom.mpn = fp.mpn;
        if (src.bom.manufacturer.empty()) src.bom.manufacturer = part.manufacturer;
        require(src.bom.supplier.empty() == src.bom.supplier_part.empty(), ref + " incomplete supplier");
        if (src.bom.height_mm) require(*src.bom.height_mm > 0, ref + " invalid height");

        if (shapes.contains(fp.top_level_index)) {
            const auto& shape = *shapes.at(fp.top_level_index);
            const auto& fab = shape.body_world;
            const auto& outline = fab.empty() ? shape.active_courtyard() : fab;
            src.kind = fab.empty() ? "Courtyard" : "Body";
            src.rings = outline.polygons_world;
            for (const auto& item : outline.shapes_world) {
                if (item.kind != Shape::Kind::Circle) continue;
                auto& ring = src.rings.emplace_back();
                for (int i = 0; i < 64; ++i) {
                    const double a = i * std::numbers::pi / 32;
                    ring.push_back(item.a + Vec2{std::cos(a), std::sin(a)} * item.r);
                }
            }
        }
        // Never label a pad envelope as the physical body.
        if (src.rings.empty()) {
            Box bounds;
            for (const auto& pad : fp.pads) bounds.add(pad.copper_shape_world().bbox());
            if (!bounds.empty() && bounds.x0 < bounds.x1 && bounds.y0 < bounds.y1) {
                src.kind = "Footprint";
                src.rings.push_back(Shape::rect(bounds.x0, bounds.y0, bounds.x1, bounds.y1).pts);
            }
        }
    }
    for (const auto& [ref, data] : opt.bom) require(result.contains(ref), "unknown BOM reference " + ref);
    return result;
}

std::string coordinate(double um) {
    require(std::abs(um) < 1e7, "coordinate outside 4.6 format");
    const auto nm = std::llround(um * 1000);
    require(std::abs(nm) < 10'000'000'000LL, "rounded coordinate outside 4.6 format");
    return std::to_string(nm);
}

std::string header(std::size_t layer) {
    return "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Component,L" + std::to_string(layer) +
        (layer == 1 ? ",Top*%\n" : ",Bot*%\n") +
        "%TF.FilePolarity,Positive*%\n%TF.Part,Single*%\n%TF.SameCoordinates,Original*%\n%LPD*%\nG01*\n"
        "%TA.AperFunction,ComponentMain*%\n%ADD10C,0.3*%\n%TD*%\n"
        "%TA.AperFunction,ComponentOutline,Body*%\n%ADD11C,0.1*%\n%TD*%\n"
        "%TA.AperFunction,ComponentPin*%\n%ADD12P,0.36X4X0*%\n%TD*%\n"
        "%TA.AperFunction,ComponentPin*%\n%ADD13C,0.1*%\n%TD*%\n"
        "%TA.AperFunction,ComponentOutline,Courtyard*%\n%ADD14C,0.1*%\n%TD*%\n"
        "%TA.AperFunction,ComponentOutline,Footprint*%\n%ADD15C,0.1*%\n%TD*%\n";
}

}  // namespace

GerberX3Files GerberX3Exporter::write(const KiCadPcb& pcb, const GerberX3Options& options) {
    const auto layers = pcb.copper_layer_names();
    require(layers.size() >= 2 && layers.front() == "F.Cu" && layers.back() == "B.Cu", "unknown copper stack");
    GerberX3Files files{header(1), header(layers.size()), {}};
    const auto o = origin(pcb, options);
    auto xy = [o](Vec2 p) { return "X" + coordinate(p.x - o.x) + "Y" + coordinate(o.y - p.y); };
    for (const auto& [ref, src] : sources(pcb, options)) {
        if (!src.part.in_position_file) continue;
        const auto& fp = *src.fp;
        const bool back = fp.layer == "B.Cu";
        auto& out = back ? files.bottom : files.top;
        auto attr = [&](Text key, Text value) {
            if (!value.empty()) out += "%TO." + std::string(key) + "," + escape(value) + "*%\n";
        };
        out += "D10*\n";
        attr("C", ref);
        attr("CRot", number(std::remainder(fp.rotation_deg + (back ? 180 : 0), 360.0)));
        attr("CMfr", src.bom.manufacturer);
        attr("CMPN", src.bom.mpn);
        attr("CVal", src.part.value);
        attr("CMnt", mount(fp));
        attr("CFtp", src.footprint);
        attr("CLbN", src.library);
        if (src.bom.height_mm) attr("CHgt", number(*src.bom.height_mm));
        if (!src.bom.supplier.empty())
            out += "%TO.CSup," + escape(src.bom.supplier) + "," + escape(src.bom.supplier_part) + "*%\n";
        out += xy(fp.position_um) + "D03*\n";
        for (const auto& ring : src.rings) {
            require(ring.size() >= 3, ref + " incomplete outline");
            out += src.kind == "Body" ? "D11*\n" : src.kind == "Courtyard" ? "D14*\n" : "D15*\n";
            out += xy(ring.front()) + "D02*\n";
            for (std::size_t i = 1; i < ring.size(); ++i) out += xy(ring[i]) + "D01*\n";
            if (xy(ring.back()) != xy(ring.front())) out += xy(ring.front()) + "D01*\n";
        }
        for (const auto& pad : fp.pads) {
            if (pad.pad_number.empty() || pad.pad_type == "np_thru_hole") continue;
            out += pad.pad_number == "1" || pad.pad_number == "A1" ? "D12*\n" : "D13*\n";
            out += "%TO.P," + escape(ref) + "," + escape(pad.pad_number);
            if (!pad.pin_function.empty()) out += "," + escape(pad.pin_function);
            out += "*%\n" + xy(pad.position_um) + "D03*\n";
        }
        out += "%TD*%\n";
    }
    files.top += "M02*\n";
    files.bottom += "M02*\n";
    files.sha256 = input_sha256(files.top) + "  top.gbr\n" + input_sha256(files.bottom) + "  bottom.gbr\n";
    return files;
}

namespace {

std::string decode(Text s) {
    std::string out;
    while (!s.empty()) {
        const char c = s.front();
        s.remove_prefix(1);
        if (c != '\\') {
            out += c;
            continue;
        }
        const std::size_t digits = s.starts_with('u') ? 4 : s.starts_with('U') ? 8 : 0;
        require(digits && s.size() > digits, "bad attribute escape");
        unsigned cp = 0;
        const auto end = s.data() + digits + 1;
        const auto r = std::from_chars(s.data() + 1, end, cp, 16);
        require(r.ec == std::errc{} && r.ptr == end && cp > 0 && cp <= 0x10ffff &&
                (cp < 0xd800 || cp > 0xdfff), "invalid Unicode escape");
        s.remove_prefix(digits + 1);
        if (cp < 128) out += static_cast<char>(cp);
        else {
            const int tails = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            const unsigned lead = tails == 1 ? 0xc0u : tails == 2 ? 0xe0u : 0xf0u;
            out += static_cast<char>(lead | (cp >> (6 * tails)));
            for (int i = tails - 1; i >= 0; --i)
                out += static_cast<char>(0x80u | ((cp >> (6 * i)) & 63u));
        }
    }
    return out;
}

std::vector<std::string> fields(Text s, char separator = ',') {
    std::vector<std::string> result;
    for (;;) {
        const auto pos = s.find(separator);
        require(result.size() < 32, "too many fields");
        result.push_back(decode(s.substr(0, pos)));
        if (pos == Text::npos) return result;
        s.remove_prefix(pos + 1);
    }
}

struct Reader {
    GerberX3Layer layer;
    GerberX3Component part;
    std::optional<GerberX3Pin> pin;
    bool pending_pin = false;
    std::size_t pin_bytes = 0;
    std::set<std::string> file_attrs, attrs, refs;
    std::map<int, std::string> apertures;
    std::string function, selected;
    bool defined = false, flashed = false, drawing = false, done = false;
    int width = 0;
    double unit = 0, step = 0;
    std::optional<double> x, y;
    Vec2 start;
    int segments = 0;

    void clear() {
        if (!function.empty()) require(defined, "unused aperture function");
        if (!attrs.empty()) {
            require(flashed && !pending_pin && !drawing, part.reference + " incomplete component");
            require(layer.components.size() < 100000, "component limit");
            layer.components.push_back(std::move(part));
            part = {};
        }
        function.clear();
        pin.reset();
        defined = flashed = false;
        attrs.clear();
    }

    void object(const std::vector<std::string>& f) {
        const auto& key = f[0];
        require(function.empty() && !drawing && f.size() >= 2 && !f[1].empty(), "bad " + key);
        if (key == "TO.P") {
            // Mechanical mounting holes can carry a location without an electrical pin number.
            require(flashed && !pending_pin && (f.size() == 3 || f.size() == 4) && f[1] == part.reference &&
                    (!f[2].empty() || ((part.mount == "Other" || part.mount == "TH") && f.size() == 3)),
                    part.reference + " invalid pin identity");
            pin.emplace().number = f[2];
            pending_pin = true;
            if (f.size() == 4) pin->name = f[3];
            return;
        }
        require(!flashed && attrs.insert(key).second && f.size() == (key == "TO.CSup" ? 3u : 2u),
                part.reference + " duplicate or late " + key + " (missing TD?)");
        const auto& v = f[1];
        if (key == "TO.C") part.reference = v;
        else if (key == "TO.CRot") part.rotation_deg = decimal(v);
        else if (key == "TO.CMfr") part.bom.manufacturer = v;
        else if (key == "TO.CMPN") part.bom.mpn = v;
        else if (key == "TO.CVal") part.value = v;
        else if (key == "TO.CFtp") part.footprint = v;
        else if (key == "TO.CLbN") part.library = v;
        else if (key == "TO.CMnt") {
            require(v == "SMD" || v == "TH" || v == "Other", "invalid mount");
            part.mount = v;
        } else if (key == "TO.CHgt") {
            part.bom.height_mm = decimal(v);
            require(*part.bom.height_mm > 0, "invalid height");
        } else if (key == "TO.CSup") {
            require(!f[2].empty(), "missing supplier part");
            part.bom.supplier = v;
            part.bom.supplier_part = f[2];
        } else require(key == "TO.CLbD" || key == "TO.CPgN" || key == "TO.CPgD", "unsupported " + key);
    }

    void extended(Text s) {
        if (s == "TD") return clear();
        if (s == "TD.P") {
            require(pin && !pending_pin, "unused pin attribute");
            pin.reset();
            return;
        }
        if (s == "LPD") return;
        if (s.starts_with("FSLAX")) {
            require(!width && s.size() == 10 && s[7] == 'Y' && s.substr(5, 2) == s.substr(8) &&
                    s[5] >= '1' && s[5] <= '6' && s[6] >= '1' && s[6] <= '7', "bad coordinate format");
            width = s[5] - '0' + s[6] - '0';
            step = 1;
            for (int i = 0; i < s[6] - '0'; ++i) step /= 10;
            return;
        }
        if (s == "MOMM" || s == "MOIN") {
            require(!unit, "duplicate units");
            unit = s == "MOMM" ? 1000 : 25400;
            return;
        }
        if (s.starts_with("ADD")) {
            const auto end = s.find_first_not_of("0123456789", 3);
            require(unit && !function.empty() && end != Text::npos && s.substr(end + 1).starts_with(','),
                    "invalid aperture definition");
            const int code = integer(s.substr(3, end - 3));
            const auto args = fields(s.substr(end + 2), 'X');
            const char shape = s[end];
            require(code >= 10 && apertures.size() < 4096 && apertures.emplace(code, function).second &&
                    decimal(args[0]) > 0, "bad or duplicate aperture");
            if (shape == 'P') {
                require((args.size() == 2 || args.size() == 3) && integer(args[1]) >= 3 &&
                        integer(args[1]) <= 12, "invalid polygon aperture");
                if (args.size() == 3) decimal(args[2]);
            } else if (shape == 'R' || shape == 'O')
                require(args.size() == 2 && decimal(args[1]) > 0, "invalid aperture dimensions");
            else require(shape == 'C' && args.size() == 1, "unsupported aperture");
            defined = true;
            return;
        }
        const auto f = fields(s);
        const auto& key = f[0];
        if (key.starts_with("TO.")) return object(f);
        if (key == "TA.AperFunction") {
            require(attrs.empty() && function.empty(), "missing TD before aperture");
            if (f.size() == 3 && f[1] == "ComponentOutline" &&
                (f[2] == "Body" || f[2] == "Courtyard" || f[2] == "Footprint")) function = f[2];
            else {
                require(f.size() == 2 && (f[1] == "ComponentMain" || f[1] == "ComponentPin"),
                        "invalid aperture function");
                function = f[1];
            }
            return;
        }
        require(key.starts_with("TF.") && file_attrs.size() < 128 && file_attrs.insert(key).second,
                "unknown command or repeated file attribute " + key);
        if (key == "TF.FileFunction") {
            require(f.size() == 4 && f[1] == "Component" && f[2].starts_with('L'), "not a component layer");
            layer.copper_layer = integer(Text(f[2]).substr(1));
            layer.side = f[3];
            require((layer.side == "Top" && layer.copper_layer == 1) ||
                    (layer.side == "Bot" && layer.copper_layer >= 2), "inconsistent side");
        } else if (key == "TF.FilePolarity") require(f.size() == 2 && f[1] == "Positive", "invalid polarity");
        else if (key == "TF.SameCoordinates") {
            require(f.size() <= 2, "invalid coordinate identifier");
            if (f.size() == 2) layer.same_coordinates = f[1];
        } else if (key == "TF.Part") {
            require(f.size() == 2 && (f[1] == "Single" || f[1] == "Array"), "invalid part");
        } else if (key == "TF.MD5")
            require(f.size() == 2 && f[1].size() == 32 &&
                    f[1].find_first_not_of("0123456789ABCDEFabcdef") == Text::npos, "bad MD5");
    }

    void plot(Text s) {
        if (s.starts_with("G04") || s == "G75" || s == "G01") return;
        if (s == "M02") {
            require(function.empty() && attrs.empty(), part.reference + " missing TD");
            done = true;
            return;
        }
        if (s.starts_with("G01")) s.remove_prefix(3);
        if (s.starts_with('D') && s != "D01" && s != "D02" && s != "D03") {
            const int code = integer(s.substr(1));
            require(!drawing && apertures.contains(code), "unknown aperture or unclosed outline");
            selected = apertures.at(code);
            return;
        }
        require(width && unit && !layer.side.empty() && !selected.empty() && function.empty(),
                "incomplete layer format");
        auto axis = [&](char name, std::optional<double>& value) {
            if (!s.starts_with(name)) return;
            s.remove_prefix(1);
            const bool negative = s.starts_with('-');
            if (negative || s.starts_with('+')) s.remove_prefix(1);
            const auto n = s.find_first_not_of("0123456789");
            require(n > 0 && n <= static_cast<std::size_t>(width), "invalid coordinate");
            value = decimal(s.substr(0, n)) * step * (negative ? -unit : unit);
            s.remove_prefix(n);
        };
        axis('X', x);
        axis('Y', y);
        require(x && y, "undefined coordinate");
        const Vec2 p{*x, *y};
        if (selected == "ComponentMain") {
            require(!flashed && s == "D03" && !part.reference.empty() && attrs.contains("TO.CRot") &&
                    refs.insert(part.reference).second, part.reference + " missing identity/rotation or duplicate main");
            part.centroid_um = p;
            part.side = layer.side;
            flashed = true;
        } else if (selected == "ComponentPin") {
            require(flashed && s == "D03" && pin, part.reference + " missing pin attribute");
            pin->position_um = p;
            if (pin->number == "1" || (pin->number == "A1" && !part.pin1_um)) part.pin1_um = p;
            // Object attributes persist across flashes, including split lands.
            pin_bytes += sizeof(GerberX3Pin) + pin->number.size() + pin->name.size();
            require(pin_bytes <= 64 * 1024 * 1024, "expanded pin limit");
            part.pins.push_back(*pin);
            pending_pin = false;
        } else {
            require(flashed && !pin, "orphan outline");
            if (s == "D02") {
                require(!drawing, "open outline");
                start = p;
                segments = 0;
                drawing = true;
            } else {
                require(s == "D01" && drawing, "invalid outline operation");
                ++segments;
                if (p.x == start.x && p.y == start.y) {
                    require(segments >= 3, "degenerate outline");
                    drawing = false;
                }
            }
            if (part.outline_kind.empty() || (selected == "Body" && part.outline_kind != "Body")) {
                part.outline_kind = selected;
                part.outline_um = {};
            }
            if (part.outline_kind == selected) part.outline_um.add(p);
        }
    }
};

}  // namespace

GerberX3Layer GerberX3Parser::parse(Text bytes) {
    require(bytes.size() <= 64 * 1024 * 1024, "file limit");
    Reader reader;
    std::size_t commands = 0;
    while (!bytes.empty()) {
        const auto first = bytes.find_first_not_of(" \t\r\n");
        if (first == Text::npos) break;
        bytes.remove_prefix(first);
        require(!reader.done && ++commands <= 2'000'000, "data after M02 or command limit");
        const bool ext = bytes.starts_with('%');
        if (ext) bytes.remove_prefix(1);
        const auto end = bytes.find('*');
        require(end > 0 && end <= 16384, "missing terminator or oversized command");
        const auto body = bytes.substr(0, end);
        require(body.find_first_of("%\r\n\0", 0, 4) == Text::npos, "invalid command framing");
        bytes.remove_prefix(end + 1);
        if (ext) {
            require(bytes.starts_with('%'), "missing closing percent");
            bytes.remove_prefix(1);
            reader.extended(body);
        } else reader.plot(body);
    }
    require(reader.done && reader.unit && reader.width && !reader.layer.side.empty(), "incomplete layer");
    return std::move(reader.layer);
}

namespace {

struct Comparison {
    std::vector<GerberX3Finding> issues;
    std::string ref;

    void compare(const std::string& key, const std::string& expected, const std::string& actual) {
        if (expected != actual) issues.push_back({ref, key, expected, actual, {}});
    }

    void numeric(const std::string& key, double expected, double actual, bool angle = false) {
        const double delta = angle ? std::remainder(actual - expected, 360.0) : actual - expected;
        // One 4.6 output grid step (1 nm). Allow only binary conversion noise at the boundary.
        if (std::abs(delta) > (angle ? 0.01 : 0.001) + 1e-9)
            issues.push_back({ref, key, number(expected), number(actual), delta});
    }

    void point(const std::string& key, Vec2 expected, Vec2 actual) {
        numeric(key + ".x_um", expected.x, actual.x);
        numeric(key + ".y_um", expected.y, actual.y);
    }

    void board(const Source& src, const GerberX3Component& c, Vec2 o) {
        const auto& fp = *src.fp;
        auto location = [o](Vec2 p) { return Vec2{p.x - o.x, o.y - p.y}; };
        const bool bottom = fp.layer == "B.Cu";
        compare("side", bottom ? "Bot" : "Top", c.side);
        point("centroid", location(fp.position_um), c.centroid_um);
        numeric("rotation_deg", fp.rotation_deg, c.rotation_deg - (bottom ? 180 : 0), true);
        compare("mount", mount(fp), c.mount);
        compare("value", src.part.value, c.value);
        compare("footprint", src.footprint, c.footprint);
        compare("library", src.library, c.library);
        compare("mpn", src.bom.mpn, c.bom.mpn);
        compare("manufacturer", src.bom.manufacturer, c.bom.manufacturer);
        compare("supplier", src.bom.supplier, c.bom.supplier);
        compare("supplier_part", src.bom.supplier_part, c.bom.supplier_part);
        compare("height_mm", src.bom.height_mm ? number(*src.bom.height_mm) : "",
                c.bom.height_mm ? number(*c.bom.height_mm) : "");
        compare("outline", src.kind, c.outline_kind);
        Box box;
        for (const auto& ring : src.rings) for (Vec2 v : ring) box.add(location(v));
        if (!box.empty() && !c.outline_um.empty()) {
            point("outline.min", {box.x0, box.y0}, {c.outline_um.x0, c.outline_um.y0});
            point("outline.max", {box.x1, box.y1}, {c.outline_um.x1, c.outline_um.y1});
        } else if (box.empty() != c.outline_um.empty())
            compare("outline.bounds", box.empty() ? "absent" : "present", c.outline_um.empty() ? "absent" : "present");

        // A split land can have several flashes with the same pin number.
        std::map<std::string, std::vector<GerberX3Pin>> expected, actual;
        for (const auto& p : fp.pads) {
            if (!p.pad_number.empty() && p.pad_type != "np_thru_hole")
                expected[p.pad_number].push_back({p.pad_number, p.pin_function, location(p.position_um)});
        }
        for (const auto& p : c.pins) actual[p.number].push_back(p);
        for (const auto& [id, pins] : actual) expected.try_emplace(id);
        auto less = [](const GerberX3Pin& a, const GerberX3Pin& b) {
            return std::tie(a.position_um.x, a.position_um.y, a.name) <
                   std::tie(b.position_um.x, b.position_um.y, b.name);
        };
        for (auto& [id, pins] : expected) {
            auto& found = actual[id];
            const auto key = "pin." + id;
            compare(key + ".count", std::to_string(pins.size()), std::to_string(found.size()));
            std::sort(pins.begin(), pins.end(), less);
            std::sort(found.begin(), found.end(), less);
            for (std::size_t i = 0; i < std::min(pins.size(), found.size()); ++i) {
                compare(key + ".name", pins[i].name, found[i].name);
                point(key, pins[i].position_um, found[i].position_um);
            }
        }
    }

    void placement(Text csv, const std::map<std::string, Source>& parts,
                   const std::map<std::string, const GerberX3Component*>& seen, Vec2 o, const std::string& variant) {
        require(csv.size() <= 16 * 1024 * 1024, "CPL size limit");
        const auto rows = detail::read_csv(csv, "X3 CPL");
        const detail::Row native{"Ref", "Val", "Package", "PosX", "PosY", "Rot", "Side"};
        detail::Row header{"variant", "ref", "value", "mpn", "footprint", "x", "y", "angle", "side"};
        if (!rows.empty() && rows.front().size() == 10) header.push_back("dnp");
        require(!rows.empty() && (rows.front() == native || rows.front() == header), "unknown CPL header");
        const bool board_frame = rows.front() == header;
        std::set<std::string> listed;
        for (std::size_t i = 1; i < rows.size(); ++i) {
            const auto& row = rows[i];
            require(row.size() == rows.front().size(), "bad CPL row " + std::to_string(i + 1));
            ref = row[board_frame ? 1 : 0];
            if (board_frame) compare("cpl.variant", variant, row[0]);
            if (row.size() == 10) {
                require(row[9] == "true" || row[9] == "false", ref + " invalid CPL DNP");
                if (row[9] == "true") {
                    if (!parts.contains(ref) || !parts.at(ref).part.dnp) compare("cpl.dnp", "false", "true");
                    continue;
                }
            }
            if (!listed.insert(ref).second) compare("cpl.count", "one", "duplicate");
            if (!parts.contains(ref) || !parts.at(ref).part.in_position_file)
                compare("cpl.fitted", "absent", "present");
            if (!seen.contains(ref)) {
                compare("cpl.component", "present", "absent");
                continue;
            }
            const auto& c = *seen.at(ref);
            const bool back = c.side == "Bot";
            const std::size_t col = board_frame ? 5 : 3;
            compare("cpl.side", board_frame ? (back ? "back" : "front") : (back ? "bottom" : "top"), row[col + 3]);
            compare("cpl.value", c.value, row[board_frame ? 2 : 1]);
            if (board_frame) compare("cpl.mpn", c.bom.mpn, row[3]);
            const auto package = c.library.empty() ? c.footprint : c.library + ":" + c.footprint;
            compare("cpl.footprint", board_frame ? package : c.footprint, row[col - 1]);
            require(!row[col + 2].empty(), ref + " unverified CPL rotation");
            Vec2 p{1000 * decimal(row[col]), 1000 * decimal(row[col + 1])};
            if (board_frame) p = {p.x - o.x, o.y - p.y};
            point("cpl.centroid", c.centroid_um, p);
            numeric("cpl.rotation_deg", c.rotation_deg - (back ? 180 : 0), decimal(row[col + 2]), true);
        }
        for (const auto& [name, src] : parts) {
            ref = name;
            if (src.part.in_position_file && !listed.contains(ref)) compare("cpl.fitted", "present", "absent");
        }
    }
};

}  // namespace

std::vector<GerberX3Finding> GerberX3Verifier::verify(const KiCadPcb& pcb, const GerberX3Layer& top,
        const GerberX3Layer& bottom, std::optional<Text> cpl, const GerberX3Options& options) {
    Comparison check;
    const auto parts = sources(pcb, options);
    const auto o = origin(pcb, options);
    check.compare("top.side", "Top", top.side);
    check.compare("bottom.side", "Bot", bottom.side);
    check.compare("top.layer", "1", std::to_string(top.copper_layer));
    check.compare("bottom.layer", std::to_string(pcb.copper_layer_names().size()), std::to_string(bottom.copper_layer));
    check.compare("same_coordinates", top.same_coordinates, bottom.same_coordinates);
    std::map<std::string, const GerberX3Component*> seen;
    for (const auto* layer : {&top, &bottom}) {
        for (const auto& c : layer->components) {
            check.ref = c.reference;
            check.compare("layer.side", layer->side, c.side);
            if (!seen.emplace(c.reference, &c).second) check.compare("count", "one", "duplicate");
            if (!parts.contains(c.reference)) check.compare("component", "absent", "present");
            else {
                const auto& src = parts.at(c.reference);
                if (!src.part.in_position_file) check.compare(src.part.dnp ? "dnp" : "excluded", "absent", "present");
                else check.board(src, c, o);
            }
        }
    }
    for (const auto& [ref, src] : parts) {
        check.ref = ref;
        if (src.part.in_position_file && !seen.contains(ref)) check.compare("component", "present", "absent");
    }
    if (cpl) check.placement(*cpl, parts, seen, o, options.assembly.variant);
    return check.issues;
}

}  // namespace kr
