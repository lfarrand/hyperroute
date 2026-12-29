// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/legacy_ascii_pcb_import.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <utility>

namespace kr {
namespace {
using namespace std::string_literals;
using std::string;
using std::to_string;
using Nm = std::int64_t;
using Point = std::pair<Nm, Nm>;
using Node = std::pair<string, string>;
using Fields = std::vector<string>;
using Fidelity = ConversionFidelity;

struct Invalid {
    string reason;
};
void require(bool ok, const string& reason = "invalid record") {
    if (!ok) throw Invalid{reason};
}

int integer(const string& s, int low = 0, int high = 100000) {
    int value = 0;
    const auto end = s.data() + s.size();
    auto r = std::from_chars(s.data(), end, value);
    require(r.ec == std::errc{} && r.ptr == end && value >= low && value <= high, "invalid integer");
    return value;
}

Fields split(std::string_view line) {
    for (unsigned char c : line)
        require((c >= 32 && c < 127) || c == '\t', "non-ASCII or control character");
    Fields fields;
    for (auto i = line.find_first_not_of(" \t"); i != line.npos; i = line.find_first_not_of(" \t", i)) {
        bool quoted = line[i] == '"';
        if (quoted) ++i;
        auto j = quoted ? line.find('"', i) : line.find_first_of(" \t", i);
        require(!quoted || j != line.npos, "unclosed quote");
        auto field = line.substr(i, j - i);
        require(fields.size() < 256 && field.size() <= 256 && field.find('"') == line.npos &&
                    (!field.empty() || (!fields.empty() && (fields[0] == "PART" || fields[0] == "TEXT"))),
                "bad field");
        fields.emplace_back(field);
        if (j == line.npos) break;
        i = j + 1;
        require(!quoted || i == line.size() || line[i] == ' ' || line[i] == '\t');
    }
    return fields;
}

string decimal(Nm n) {
    auto a = std::abs(n);
    string s = (n < 0 ? "-" : "") + to_string(a / 1000000);
    if (a % 1000000) {
        s += "." + to_string(1000000 + a % 1000000).substr(1);
        while (s.back() == '0')
            s.pop_back();
    }
    return s;
}
string xy(Point p) { return decimal(p.first) + " " + decimal(p.second); }

struct Pad {
    string shape;
    Nm width = 0, height = 0, drill = 0, angle = 0, radius = 0;
};
struct Pin {
    string stack;
    Point pos;
    Nm angle;
};
struct Stroke {
    Point a, b;
    Nm width;
};
struct Shape {
    std::map<string, Pin> pins;
    std::vector<Stroke> drawing;
};
struct Part {
    string shape, device;
    Point pos{};
    Nm angle = 0;
    bool bottom = false, locked = false;
    bool placed = false, oriented = false, side = false;
    size_t line = 0;
};
struct Row {
    size_t line;
    Fields f;
};

class Reader {
    LegacyAsciiPcbImport& result;
    std::vector<Row> rows;
    size_t index = 0, objects = 0;
    int scale = 0, layers = 2;
    bool layer_count = false, mirror_about_x = false;
    std::map<int, int> inner;
    std::map<string, Shape> shapes;
    std::map<string, Pad> stacks;
    std::map<string, Part> parts;
    std::set<string> refs, nets;
    std::map<Node, string> nodes;
    std::map<Node, size_t> node_lines;
    std::map<Point, int> ends;
    string copper;
    size_t segments = 0, vias = 0, zones = 0;

    void note(Fidelity f, const string& message) { result.records.push_back({line, f, message}); }
    void omitted(const string& kind) {
        if (result.records.back().line == line && result.records.back().fidelity == Fidelity::exact)
            result.records.pop_back();
        note(Fidelity::unsupported_non_electrical, kind);
    }
    const Fields& next(size_t count = 0) {
        require(index < rows.size(), "unexpected end of input");
        const auto& row = rows[index++];
        line = row.line;
        require(!count || row.f.size() == count, "wrong field count");
        note(Fidelity::exact, row.f.front());
        return row.f;
    }
    void budget(size_t n = 1) {
        objects += n;
        require(objects <= 25000, "expanded object limit");
    }
    void units(const string& s) {
        require(!scale, "duplicate units");
        if (s == "MIL" || s == "MILS")
            scale = 25400;
        else if (s == "METRIC" || s == "MM")
            scale = 1000000;
        else if (s == "INCH" || s == "INCHES")
            scale = 25400000;
        else if (s == "UM")
            scale = 1000;
        else if (s == "DECIMIL")
            scale = 2540;
        else if (s == "BASIC")
            scale = -1;
        else
            throw Invalid{"unknown units"};
    }
    // Multiply the decimal digits before rounding once. Long inch fractions from
    // exporters can exceed 64 bits even when the result is just a few mm.
    Nm number(const string& s, bool angle = false) {
        require(scale && !s.empty() && s.size() <= 40, "missing units or excessive precision");
        bool neg = s.front() == '-';
        string digits;
        int places = -1;
        for (size_t i = neg || s.front() == '+'; i < s.size(); ++i) {
            if (s[i] == '.' && places < 0) {
                places = 0;
                continue;
            }
            require(s[i] >= '0' && s[i] <= '9', "invalid decimal");
            digits += s[i];
            if (places >= 0) ++places;
        }
        require(!digits.empty());
        int multiplier = angle ? 1000000 : scale;
        int carry = 0;
        for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
            carry += (*it - '0') * (multiplier < 0 ? 2 : multiplier);
            *it = static_cast<char>('0' + carry % 10);
            carry /= 10;
        }
        digits = to_string(carry) + digits;
        // BASIC is 1/1,500,000 mm. Divide the scaled integer by three.
        int remainder = 0;
        if (multiplier < 0)
            for (auto& c : digits) {
                int n = remainder * 10 + c - '0';
                c = static_cast<char>('0' + n / 3);
                remainder = n % 3;
            }
        auto cut = digits.size() - std::max(0, places);
        Nm n = 0;
        for (size_t i = 0; i < cut; ++i) {
            n = n * 10 + digits[i] - '0';
            require(n <= 1000000000, "coordinate overflow");
        }
        if (remainder || digits.find_first_not_of('0', cut) != string::npos) {
            require(!angle, "angle below microdegree resolution");
            if (cut == digits.size() ? remainder == 2 : digits[cut] >= '5') ++n;
            auto& last = result.records.back();
            if (last.fidelity == Fidelity::exact && last.line == line) {
                last.fidelity = Fidelity::approximated_with_bounds;
                last.detail += " (nearest nm, error <= 0.5 nm per scalar)";
            }
        }
        require(n <= (angle ? 360000000 : 1000000000));
        require(n || (digits.find_first_not_of('0') == string::npos && !remainder),
                "nonzero value below resolution");
        return neg ? -n : n;
    }
    Nm positive(const string& s) {
        auto n = number(s);
        require(n > 0, "nonpositive dimension");
        return n;
    }
    Point point(const Fields& f, size_t i = 1) {
        require(i + 1 < f.size());
        return {number(f[i]), -number(f[i + 1])};
    }
    void set_layers(const string& s) {
        require(!layer_count && copper.empty());
        layers = integer(s, 2, 32);
        require(layers % 2 == 0);
        layer_count = true;
    }
    string layer(const string& s) const {
        if (s == "TOP") return "F.Cu";
        if (s == "BOTTOM") return "B.Cu";
        int i;
        if (s.starts_with("INNER-")) {
            int id = integer(s.substr(6), 1, 63);
            require(inner.contains(id), "unknown inner layer");
            i = inner.at(id);
        } else
            i = integer(s, 1, layers);
        return i == 1 ? "F.Cu" : i == layers ? "B.Cu" : "In" + to_string(i - 1) + ".Cu";
    }
    Part& part(const string& ref) {
        string key = ref;
        for (auto& c : key)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        require(refs.insert(key).second, "duplicate reference");
        auto& p = parts[ref];
        p.line = line;
        return p;
    }
    void node(Node key, const string& net, bool repeated = false) {
        require(nets.contains(net), "undefined signal");
        auto [it, added] = nodes.emplace(key, net);
        require(added || (repeated && it->second == net), "duplicate or conflicting node");
        node_lines.emplace(key, line);
        require(nodes.size() <= 25000, "node limit");
    }
    void track(const string& net, const string& side, Nm width, Point a, Point b) {
        require(nets.contains(net) && !side.empty() && width > 0 && a != b, "invalid track");
        budget();
        ++segments;
        copper += "(segment (start " + xy(a) + ") (end " + xy(b) + ") (width " + decimal(width) +
                  ") (layer " + side + ") (net " + quote_kicad_string(net) + "))\n";
    }
    void via(const string& net, Point pos, const Pad& pad) {
        require(nets.contains(net) && pad.shape == "circle" && pad.drill > 0 && pad.drill < pad.width,
                "invalid via");
        budget();
        ++vias;
        copper += "(via (at " + xy(pos) + ") (size " + decimal(pad.width) + ") (drill " + decimal(pad.drill) +
                  ") (layers F.Cu B.Cu) (net " + quote_kicad_string(net) + "))\n";
    }
    void edge(Point a, Point b, string mid = {}, Nm width = 50000) {
        require(a != b, "zero length edge");
        budget();
        ++ends[a];
        ++ends[b];
        copper += (mid.empty() ? "(gr_line "s : "(gr_arc "s) + "(start " + xy(a) + ") " + mid + "(end " +
                  xy(b) + ") (stroke (width " + decimal(width) + ") (type default)) (layer Edge.Cuts))\n";
    }
    void board_arc(Point a, Point b, Point centre) {
        // Rotate the starting radius counterclockwise in the source frame.
        Nm x = a.first - centre.first, y = a.second - centre.second;
        Nm u = b.first - centre.first, v = b.second - centre.second;
        Point mid;
        if (x == -u && y == -v)
            mid = {centre.first + y, centre.second - x};
        else {
            require((x == 0 || y == 0) && u == y && v == -x, "unsupported arc sweep");
            // Quarter turn. Round r/sqrt(2) to the nearest nm using only
            // integer comparisons. The radius is bounded before squaring.
            auto r = std::abs(x + y);
            require(r <= 1000000000);
            Nm low = 0, high = r;
            while (low < high) {
                Nm m = (low + high) / 2;
                if ((2 * m + 1) * (2 * m + 1) < 2 * r * r)
                    low = m + 1;
                else
                    high = m;
            }
            mid = {centre.first + (x + u < 0 ? -low : low), centre.second + (y + v < 0 ? -low : low)};
            note(Fidelity::approximated_with_bounds, "arc midpoint error <= 0.5 nm per axis");
        }
        require(std::abs(mid.first) <= 1000000000 && std::abs(mid.second) <= 1000000000 && mid != a &&
                    mid != b,
                "invalid arc midpoint");
        edge(a, b, "(mid " + xy(mid) + ") ");
    }
    void graphic(Shape& shape, Point a, Point b, Nm width) {
        require(a != b && width > 0);
        shape.drawing.push_back({a, b, width});
    }
    void star();
    void cad();
    void decal(const Fields& f);
    void polygon(const Fields& f, bool pour);
    Pad stack(int count, Nm drill = 0);
    void emit();

  public:
    size_t line = 1;
    explicit Reader(LegacyAsciiPcbImport& out) : result(out) {}
    void run(std::string_view bytes, LegacyAsciiProfile profile) {
        require(bytes.size() <= 4 * 1024 * 1024, "input byte limit");
        size_t tokens = 0;
        while (!bytes.empty()) {
            auto n = bytes.find('\n');
            auto s = bytes.substr(0, n);
            if (s.ends_with('\r')) s.remove_suffix(1);
            require(line <= 50000 && s.size() <= 4096, "line limit");
            auto fields = split(s);
            tokens += fields.size();
            require(tokens <= 400000, "token limit");
            if (!fields.empty()) rows.push_back({line, std::move(fields)});
            if (n == bytes.npos) break;
            bytes.remove_prefix(n + 1);
            ++line;
        }
        if (profile == LegacyAsciiProfile::GenCad14Ascii)
            cad();
        else
            star();
        emit();
    }
};

Pad Reader::stack(int count, Nm drill) {
    Pad pad;
    pad.drill = drill;
    std::set<string> levels;
    for (int i = 0; i < count; ++i) {
        const auto& f = next();
        require(f.size() >= 3 && (f[0] == "-2" || f[0] == "-1" || f[0] == "0") && levels.insert(f[0]).second,
                "unsupported stack level");
        auto h = number(f[1]);
        if (!h) {
            require(f.size() == 3 && f[2] == "R" && !pad.drill && i > 0);
            continue;
        }
        require(h > 0);
        Nm w = h, angle = 0, radius = 0;
        string shape;
        size_t end = 3;
        if (f[2] == "R" || f[2] == "S")
            shape = f[2] == "R" ? "circle" : "rect";
        else {
            require((f[2] == "RF" || f[2] == "OF") && f.size() >= 6, "unsupported conductive pad");
            angle = number(f[3], true);
            w = positive(f[4]);
            require(!number(f[5]), "offset pad");
            end = 6;
            if (f[2] == "RF" && f.size() != 8 && f.size() > 6) radius = number(f[end++]);
            shape = f[2] == "OF" ? "oval" : radius ? "roundrect" : "rect";
        }
        if (f.size() == end + 2 && !i && !drill) {
            pad.drill = number(f[end]);
            require(pad.drill >= 0 && f[end + 1] == (pad.drill ? "P" : "N"), "unsupported plating");
        } else
            require(f.size() == end);
        if (i == 0) {
            require(f[0] == "-2");
            pad = {shape, w, h, pad.drill, angle, radius};
        } else
            require(pad.drill && shape == pad.shape && w == pad.width && h == pad.height &&
                        angle == pad.angle && radius == pad.radius,
                    "nonuniform padstack");
    }
    require(!pad.drill || count == 3, "incomplete drilled stack");
    return pad;
}

void Reader::decal(const Fields& f) {
    require(f.size() == 9 && (f[1] == "M" || f[1] == "I") && point(f, 2) == Point{} && f[7] == "0" &&
                f[8] == "0",
            "unsupported decal header");
    require(!shapes.contains(f[0]), "duplicate decal");
    auto& shape = shapes[f[0]];
    for (int i = integer(f[4]); i > 0; --i) {
        const auto& piece = next(5);
        require((piece[0] == "CLOSED" || piece[0] == "OPEN") && piece[3] == "0" && piece[4] == "27",
                "unsupported decal artwork");
        auto width = positive(piece[2]);
        auto n = integer(piece[1], 2);
        Point first = point(next(2), 0), last = first;
        for (int j = 1; j < n; ++j) {
            auto p = point(next(2), 0);
            graphic(shape, last, p, width);
            last = p;
        }
        if (piece[0] == "CLOSED" && last != first) graphic(shape, last, first, width);
    }
    for (int i = integer(f[5], 1); i > 0; --i) {
        const auto& pin = next(6);
        require(pin[0] == "T" && pin[5] != "0" && shape.pins.emplace(pin[5], Pin{"", point(pin), 0}).second,
                "bad terminal");
        if (point(pin, 3) != point(pin)) omitted("pin label offset");
    }
    std::map<string, string> names;
    for (int i = integer(f[6], 1); i > 0; --i) {
        const auto& p = next(3);
        string key = to_string(stacks.size());
        require(p[0] == "PAD" && (p[1] == "0" || shape.pins.contains(p[1])) &&
                    names.emplace(p[1], key).second,
                "bad stack reference");
        stacks.emplace(key, stack(integer(p[2], 1, 3)));
    }
    for (auto& [num, pin] : shape.pins) {
        auto key = names.contains(num) ? num : "0";
        require(names.contains(key), "missing terminal stack");
        pin.stack = names.at(key);
    }
}

void Reader::polygon(const Fields& f, bool pour) {
    require(f.size() == (pour ? 8u : 6u) && f[4] == "1" && f[5] == "0" &&
                (pour ? f[1] == "POUROUT" : f[1] == "BOARD" || f[1] == "KEEPOUT"),
            "unknown polygon or flags");
    auto origin = point(f, 2);
    auto& piece = next(5);
    require(pour ? (piece[0] == "POLY" && piece[2] == "0") : (piece[0] == "CLOSED" && piece[3] == "0"));
    Nm width = number(piece[pour ? 3 : 2]);
    require(width >= 0);
    std::vector<Point> pts;
    for (int n = integer(piece[1], 3, 10000); n > 0; --n) {
        auto p = point(next(2), 0);
        p.first += origin.first;
        p.second += origin.second;
        require(std::abs(p.first) <= 1000000000 && std::abs(p.second) <= 1000000000);
        pts.push_back(p);
    }
    if (pts.back() == pts.front()) pts.pop_back();
    require(pts.size() >= 3 && std::set<Point>(pts.begin(), pts.end()).size() == pts.size(),
            "degenerate polygon");
    if (f[1] == "BOARD") {
        require(piece[4] == "0");
        for (size_t i = 0; i < pts.size(); ++i)
            edge(pts[i], pts[(i + 1) % pts.size()], {}, width ? width : 50000);
        return;
    }
    budget(pts.size());
    ++zones;
    string rule;
    if (pour) {
        require(nets.contains(f[7]) && width > 0, "unknown pour net or width");
        rule = "(net " + quote_kicad_string(f[7]) + ") (connect_pads yes (clearance 0.2)) (min_thickness " +
               decimal(width) + ") (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))";
    } else
        rule = "(keepout (tracks not_allowed) (vias not_allowed) (pads not_allowed) (copperpour not_allowed) "
               "(footprints not_allowed))";
    copper += "(zone (layer " + layer(piece[4]) + ") (name " + quote_kicad_string(f[0]) +
              ") (hatch edge 0.5) " + rule + " (polygon (pts";
    for (auto p : pts)
        copper += " (xy " + xy(p) + ")";
    copper += ")))\n";
}

void Reader::star() {
    string section, net, side;
    std::map<string, string> types;
    std::map<string, Pad> via_types;
    std::optional<Point> prev;
    Nm width = 0;
    bool ended = false, header = false, needVertex = false;
    auto terminal = [](const string& key) -> Node {
        auto i = key.rfind('.');
        require(i != string::npos && i > 0 && i + 1 < key.size(), "malformed node");
        return {key.substr(0, i), key.substr(i + 1)};
    };
    while (index < rows.size()) {
        const auto& f = next();
        const string& k = f[0];
        if (index == 1 && k.starts_with('!')) {
            const auto version = k.rfind("-V"), suffix = k.rfind('-');
            require(version != string::npos && version > 1 && suffix > version + 2, "malformed header");
            const auto v = k.substr(version + 2, suffix - version - 2);
            const auto dot = v.find('.');
            require(dot != string::npos && dot > 0 && dot + 1 < v.size() &&
                        v.find('.', dot + 1) == string::npos &&
                        v.find_first_not_of("0123456789.") == string::npos,
                    "malformed version");
            require(k.ends_with('!') && f.size() == 6 && f[1] == "DESIGN" && f[2] == "DATABASE" &&
                        f[3] == "ASCII" && f[4] == "FILE" && f[5] == "1.0",
                    "malformed header");
            units(k.substr(suffix + 1, k.size() - suffix - 2));
        } else if (k == "*REMARK*")
            omitted("comment");
        else if (k == "*PCB*") {
            require(!header);
            header = true;
            section = k;
        } else if (!header)
            throw Invalid{"expected *PCB*"};
        else if (k == "*END*") {
            require(f.size() == 1 && index == rows.size());
            ended = true;
        } else if (k == "*UNITS*") {
            require(section == "*PCB*" && f.size() <= 2);
            units(f.size() == 2 ? f[1] : next(1)[0]);
        } else if (k == "*SIGNAL*") {
            require(!needVertex &&
                        (section == "*NET*" || section == "*ROUTE*" || section == "*CONNECTION*") &&
                        (f.size() == 2 || (f.size() >= 4 && f.size() <= 5 && f[2] == "0" && f[3] == "-2" &&
                                           (f.size() == 4 || f[4] == ";"))),
                    "bad signal");
            net = f[1];
            prev.reset();
            require(nets.insert(net).second || section == "*ROUTE*", "duplicate signal");
        } else if (k.starts_with('*')) {
            require(!needVertex && (k == "*PARTDECAL*" || k == "*PARTTYPE*" || k == "*PART*" ||
                                    k == "*VIA*" || k == "*CONNECTION*" || k == "*NET*" || k == "*ROUTE*" ||
                                    k == "*LINES*" || k == "*POUR*" || k == "*MISC*"),
                    "unsupported section " + k);
            section = k;
            net.clear();
            prev.reset();
        } else if (section == "*PCB*" && f.size() == 2 &&
                   (k == "MAXLAYER" || k == "MAXIMUMLAYER" || k == "LAYERS"))
            set_layers(f[1]);
        else if (section == "*PCB*" && k == "UNITS" && f.size() == 2) {
            if (f[1] == "0" || f[1] == "1" || f[1] == "2") {
                require(scale != 0);
                omitted("display units");
            } else
                units(f[1]);
        } else if (section == "*PCB*" && k == "ORIGIN" && f.size() == 3) {
            require(point(f) == Point{});
        } else if (section == "*PARTDECAL*")
            decal(f);
        else if (section == "*VIA*") {
            require(f.size() == 3 && !via_types.contains(k));
            via_types.emplace(k, stack(integer(f[2], 3, 3), positive(f[1])));
        } else if (section == "*PARTTYPE*") {
            require((f.size() == 2 || (f.size() == 8 && f[3] == "0" && f[4] == "0" && f[5] == "0" &&
                                       f[6] == "0" && f[7] == "Y")) &&
                        types.emplace(k, f[1]).second,
                    "unsupported part type");
        } else if (section == "*PART*") {
            require(f.size() == 7 || (f.size() == 12 && f[7] == "0" && f[8] == "-1" && f[9] == "0" &&
                                      f[10] == "-1" && f[11] == "0"));
            auto& p = part(k);
            p.shape = types.contains(f[1]) ? types.at(f[1]) : f[1];
            p.pos = point(f, 2);
            p.angle = number(f[4], true);
            p.locked = f[5] == "G" || f[5] == "1";
            p.bottom = f[6] == "M" || f[6] == "1";
            require((p.locked || f[5] == "U" || f[5] == "0") && (p.bottom || f[6] == "N" || f[6] == "0"));
            p.placed = p.oriented = p.side = true;
        } else if (section == "*LINES*" || section == "*POUR*")
            polygon(f, section == "*POUR*");
        else if (section == "*MISC*" && (k == "TITLE" || k == "DATE" || k == "AUTHOR"))
            omitted(k);
        else if (!net.empty()) {
            if (k.find('.') != string::npos && (k[0] < '0' || k[0] > '9') && k[0] != '-' && k[0] != '+' &&
                k[0] != '.') {
                require(!needVertex);
                for (auto& token : f)
                    node(terminal(token), net, section == "*ROUTE*");
                prev.reset();
            } else {
                require(section != "*NET*" && (f.size() == 5 || f.size() == 6), "invalid route vertex");
                auto pos = point(f, 0);
                if (prev) track(net, side, width, *prev, pos);
                if (f[2] == "65") {
                    require(prev && f.size() == 5 && f[4] == "768" && positive(f[3]) == width,
                            "invalid route terminator");
                    needVertex = false;
                    prev.reset();
                    continue;
                }
                auto newSide = layer(f[2]);
                require(!prev || side == newSide || f.size() == 6, "missing transition via");
                side = newSide;
                width = positive(f[3]);
                require(f[4] == "0" || f[4] == "1536" || f[4] == "768" || (f[4] == "256" && f.size() == 6),
                        "unsupported route flags");
                if (f.size() == 6) {
                    require(via_types.contains(f[5]), "unknown via");
                    via(net, pos, via_types.at(f[5]));
                }
                needVertex = !prev;
                prev = pos;
            }
        } else
            throw Invalid{"unsupported record " + k};
    }
    require(ended && !needVertex, "truncated board or route");
}

void Reader::cad() {
    mirror_about_x = true;
    // A complete through stack can use sparse inner identifiers. Preserve
    // their physical order and require every through stack to agree.
    std::set<int> ids;
    for (const auto& row : rows) {
        const auto& f = row.f;
        if (f.size() == 5 && f[0] == "PAD" && f[2].starts_with("INNER-")) {
            line = row.line;
            ids.insert(integer(f[2].substr(6), 1, 63));
        }
    }
    int ordinal = 2;
    for (int id : ids)
        inner.emplace(id, ordinal++);
    std::set<string> sections, devices, levels;
    std::map<string, Pad> pads;
    std::map<string, Nm> tracks;
    string section, key, net, side, base;
    Nm width = 0;
    Part* current = nullptr;
    bool version = false;
    auto finish_stack = [&] {
        if (key.empty()) return;
        auto& pad = stacks.at(key);
        require(pad.drill ? (levels.contains("F.Cu") && levels.contains("B.Cu") &&
                             levels.size() == static_cast<size_t>(layers))
                          : (levels.size() == 1 && levels.contains("F.Cu")),
                "incomplete or unsupported stack");
        levels.clear();
        base.clear();
    };
    while (index < rows.size()) {
        const auto& f = next();
        const auto& k = f[0];
        if (k.starts_with('$')) {
            require(f.size() == 1);
            if (!section.empty()) {
                require(k == "$END" + section, "mismatched section end");
                if (section == "HEADER") {
                    require(version && scale, "incomplete header");
                    if (!ids.empty()) {
                        if (!layer_count) set_layers(to_string(ids.size() + 2));
                        require(static_cast<size_t>(layers - 2) == ids.size(), "inconsistent layer count");
                    } else
                        for (int i = 2; i < layers; ++i)
                            inner.emplace(i - 1, i);
                }
                if (section == "PADSTACKS") finish_stack();
                section.clear();
                key.clear();
                net.clear();
            } else {
                section = k.substr(1);
                require((index == 1
                             ? section == "HEADER"
                             : section == "BOARD" || section == "PADS" || section == "PADSTACKS" ||
                                   section == "ARTWORKS" || section == "SHAPES" || section == "COMPONENTS" ||
                                   section == "DEVICES" || section == "SIGNALS" || section == "TRACKS" ||
                                   section == "ROUTES") &&
                            sections.insert(section).second,
                        "invalid section " + k);
            }
        } else if (section == "HEADER") {
            if (k == "GENCAD") {
                require(!version && f.size() == 2 && f[1] == "1.4", "expected version 1.4");
                version = true;
            } else if (k == "UNITS" && f.size() == 2)
                units(f[1]);
            else if (k == "LAYERS" && f.size() == 2)
                set_layers(f[1]);
            else if (k == "ORIGIN" && f.size() == 3)
                require(point(f) == Point{});
            else if (k == "INTERTRACK" && f.size() == 2)
                require(!number(f[1]));
            else if (k == "USER" || k == "DRAWING" || k == "REVISION")
                omitted(k);
            else
                throw Invalid{"bad header record"};
        } else if (section == "BOARD") {
            if (k == "LINE" && f.size() == 5)
                edge(point(f), point(f, 3));
            else if (k == "ARC" && f.size() == 7)
                board_arc(point(f), point(f, 3), point(f, 5));
            else
                throw Invalid{"unknown outline"};
        } else if (section == "PADS") {
            require(k == "PAD" && f.size() == 4 && !pads.contains(f[1]), "invalid pad");
            auto& p = pads[f[1]];
            p.drill = number(f[3]);
            require(p.drill >= 0);
            const auto& g = next();
            if (f[2] == "ROUND" && g.size() == 4 && g[0] == "CIRCLE") {
                require(point(g) == Point{});
                p.shape = "circle";
                p.width = p.height = 2 * positive(g[3]);
            } else {
                require((f[2] == "RECTANGULAR" && g[0] == "RECTANGLE" && g.size() == 5) ||
                            (f[2] == "OVAL" && g[0] == "OVAL" && g.size() == 5) ||
                            (f[2] == "ROUNDRECT" && g[0] == "ROUNDRECT" && g.size() == 6),
                        "unsupported conductive pad");
                p.shape = g[0] == "RECTANGLE" ? "rect" : g[0] == "OVAL" ? "oval" : "roundrect";
                p.width = positive(g[3]);
                p.height = positive(g[4]);
                require(number(g[1]) * 2 == -p.width && number(g[2]) * 2 == -p.height, "offset pad");
                if (g.size() == 6) p.radius = positive(g[5]);
            }
        } else if (section == "PADSTACKS") {
            if (k == "PADSTACK" && f.size() == 3) {
                finish_stack();
                key = f[1];
                require(!stacks.contains(key));
                stacks[key].drill = number(f[2]);
            } else {
                require(k == "PAD" && f.size() == 5 && !key.empty() && pads.contains(f[1]) &&
                            point(f, 3) == Point{},
                        "invalid layer pad");
                auto& p = stacks.at(key);
                require((base.empty() || base == f[1]) && levels.insert(layer(f[2])).second &&
                            p.drill == pads.at(f[1]).drill,
                        "nonuniform padstack");
                base = f[1];
                p = pads.at(base);
            }
        } else if (section == "SHAPES") {
            if (k == "SHAPE" && f.size() == 2) {
                key = f[1];
                require(shapes.try_emplace(key).second);
            } else {
                require(!key.empty());
                auto& shape = shapes.at(key);
                if (k == "PIN" && f.size() == 8) {
                    require(f[5] == "TOP" && f[7] == "0" &&
                                shape.pins.emplace(f[1], Pin{f[2], point(f, 3), number(f[6], true)}).second,
                            "invalid pin");
                } else if (k == "LINE" && f.size() == 5)
                    graphic(shape, point(f), point(f, 3), 100000);
                else if (k == "INSERT" && f.size() == 2 && (f[1] == "TH" || f[1] == "SMD"))
                    omitted("insertion method");
                else
                    throw Invalid{"unknown shape record"};
            }
        } else if (section == "COMPONENTS") {
            if (k == "COMPONENT" && f.size() == 2)
                current = &part(f[1]);
            else {
                require(current && f.size() >= 2);
                auto& p = *current;
                if (k == "PLACE" && f.size() == 3 && !p.placed) {
                    p.pos = point(f);
                    p.placed = true;
                } else if (k == "LAYER" && f.size() == 2 && !p.side) {
                    require(f[1] == "TOP" || f[1] == "BOTTOM");
                    p.bottom = f[1] == "BOTTOM";
                    p.side = true;
                } else if (k == "ROTATION" && f.size() == 2 && !p.oriented) {
                    p.angle = number(f[1], true);
                    p.oriented = true;
                } else if (k == "SHAPE" && p.shape.empty()) {
                    require(f.size() == 2 || (f.size() == 4 && p.side &&
                                              (p.bottom ? (f[2] == "MIRRORX" && f[3] == "FLIP")
                                                        : (f[2] == "0" && f[3] == "0"))),
                            "inconsistent mirror");
                    p.shape = f[1];
                } else if (k == "DEVICE" && f.size() == 2 && p.device.empty())
                    p.device = f[1];
                else if (k == "TEXT" || k == "SHEET")
                    omitted(k);
                else
                    throw Invalid{"invalid component attribute"};
            }
        } else if (section == "DEVICES" && f.size() == 2) {
            if (k == "DEVICE") {
                key = f[1];
                require(devices.insert(key).second);
            } else
                require(!key.empty() && (k == "PART" || k == "PACKAGE"));
            omitted(k);
        } else if (section == "SIGNALS") {
            if (k == "SIGNAL" && f.size() == 2) {
                net = f[1];
                require(nets.insert(net).second, "duplicate signal");
            } else {
                require(k == "NODE" && f.size() == 3, "bad node");
                node({f[1], f[2]}, net);
            }
        } else if (section == "TRACKS" && k == "TRACK" && f.size() == 3) {
            require(tracks.emplace(f[1], positive(f[2])).second);
        } else if (section == "ROUTES") {
            if (k == "ROUTE" && f.size() == 2) {
                net = f[1];
                require(nets.contains(net), "unknown route");
            } else if (k == "TRACK" && f.size() == 2 && tracks.contains(f[1]))
                width = tracks.at(f[1]);
            else if (k == "TRACK" && f.size() == 2 && index < rows.size() && rows[index].f[0] == "VIA") {
                // Some writers select the via diameter as a transient track
                // identifier. The explicit via stack is authoritative.
                const auto& v = rows[index].f;
                require(v.size() == 7 && stacks.contains(v[1]) &&
                        f[1] == "TRACK" + to_string(stacks.at(v[1]).width));
                width = 0;
            } else if (k == "LAYER" && f.size() == 2)
                side = layer(f[1]);
            else if (k == "LINE" && f.size() == 5)
                track(net, side, width, point(f), point(f, 3));
            else if (k == "VIA" && f.size() == 7 && f[4] == "ALL" && stacks.contains(f[1])) {
                const auto& p = stacks.at(f[1]);
                require(p.drill == positive(f[5]));
                via(net, point(f, 2), p);
            } else
                throw Invalid{"unsupported route record " + k};
        } else
            throw Invalid{"unknown record " + k};
    }
    require(section.empty() && sections.contains("ROUTES"), "truncated file");
    for (auto& [ref, p] : parts) {
        line = p.line;
        require(p.device.empty() || devices.contains(p.device), "missing device");
    }
}

void Reader::emit() {
    require(scale && !parts.empty() && !nets.empty() && !ends.empty(), "incomplete board");
    for (auto& [pt, count] : ends)
        require(count == 2, "open or branched outline");
    string text = "(kicad_pcb (version 20260206) (generator hyperroute) (layers\n";
    for (int i = 1; i <= layers; ++i)
        text += "(" +
                to_string(i == 1        ? 0
                          : i == layers ? 2
                                        : i * 2) +
                " " + layer(to_string(i)) + " signal)\n";
    text += "(1 F.Mask user) (3 B.Mask user) (13 F.Paste user) (15 B.Paste user) (25 Edge.Cuts user) (33 "
            "B.Fab user) (35 F.Fab user))\n";
    std::map<Node, string> expected = nodes;
    std::set<string> connected;
    for (auto& [ref, p] : parts) {
        line = p.line;
        require(p.placed && p.oriented && p.side && shapes.contains(p.shape),
                "incomplete placement or missing shape");
        const auto& shape = shapes.at(p.shape);
        require(!shape.pins.empty(), "empty shape");
        budget(1 + shape.pins.size() + shape.drawing.size());
        string face = p.bottom ? "B" : "F";
        text += "(footprint " + quote_kicad_string(p.shape) + " (layer " + face + ".Cu) (at " + xy(p.pos) +
                " " + decimal(p.angle) + ")";
        if (p.locked) text += " (locked yes)";
        text += " (property \"Reference\" " + quote_kicad_string(ref) + " (at 0 0) (layer " + face +
                ".Fab) (hide yes))\n";
        auto local = [&](Point pt) {
            if (p.bottom) {
                if (mirror_about_x)
                    pt.second = -pt.second;
                else
                    pt.first = -pt.first;
            }
            return xy(pt);
        };
        for (const auto& [a, b, width] : shape.drawing) {
            text += "(fp_line (start " + local(a) + ") (end " + local(b) + ") (stroke (width " +
                    decimal(width) + ") (type default)) (layer " + face + ".Fab))\n";
        }
        for (auto& [num, pin] : shape.pins) {
            require(stacks.contains(pin.stack), "missing padstack");
            auto& pad = stacks.at(pin.stack);
            Nm d = std::min(pad.width, pad.height);
            require(d > pad.drill && pad.radius >= 0 && pad.radius * 2 <= d, "invalid drill or corner");
            auto& net = expected[{ref, num}];
            Nm angle = p.angle + (p.bottom ? -1 : 1) * (pin.angle + pad.angle);
            text += "(pad " + quote_kicad_string(num) + (pad.drill ? " thru_hole " : " smd ") + pad.shape +
                    " (at " + local(pin.pos) + " " + decimal(angle) + ") (size " + decimal(pad.width) + " " +
                    decimal(pad.height) + ")";
            if (pad.drill)
                text += " (drill " + decimal(pad.drill) + ") (layers *.Cu *.Mask)";
            else
                text += " (layers " + face + ".Cu " + face + ".Paste " + face + ".Mask)";
            if (pad.radius) {
                require(pad.radius * 1000000 % d == 0, "inexact corner ratio");
                text += " (roundrect_rratio " + decimal(pad.radius * 1000000 / d) + ")";
            }
            if (!net.empty()) {
                text += " (net " + quote_kicad_string(net) + ")";
                connected.insert(net);
            }
            text += ")\n";
        }
        text += ")\n";
        require(text.size() <= 12 * 1024 * 1024, "expanded byte limit");
    }
    require(text.size() + copper.size() + 2 <= 12 * 1024 * 1024, "expanded byte limit");
    auto pcb = read_kicad_pcb(text + copper + ")\n");
    // Compare every native terminal, including unassigned ones, against the
    // source relation. Erasure detects both missing and repeated terminals.
    for (auto& fp : pcb.footprints)
        for (auto& pad : fp.pads) {
            auto it = expected.find({fp.reference, pad.pad_number});
            require(it != expected.end() && it->second == pad.net_name, "native node mismatch");
            expected.erase(it);
        }
    if (!expected.empty()) {
        if (auto it = node_lines.find(expected.begin()->first); it != node_lines.end()) line = it->second;
        throw Invalid{"unresolved signal node"};
    }
    std::set<string> actual;
    for (auto& n : pcb.nets)
        actual.insert(n.name);
    require(actual == nets && connected == nets && pcb.segments.size() == segments &&
                pcb.vias.size() == vias && pcb.zones.size() == zones,
            "native copper or signal mismatch");
    result.board = std::move(pcb);
    result.connectivity_verified = true;
}
} // namespace

LegacyAsciiPcbImport LegacyAsciiPcbImporter::parse(std::string_view bytes, LegacyAsciiProfile profile) {
    LegacyAsciiPcbImport result;
    Reader reader(result);
    try {
        reader.run(bytes, profile);
    } catch (const ParseError&) {
        result.records.push_back({reader.line, Fidelity::blocked_electrical_loss, "invalid native board"});
    } catch (const Invalid& error) {
        if (!result.records.empty() && result.records.back().line == reader.line &&
            result.records.back().fidelity == Fidelity::exact)
            result.records.pop_back();
        result.records.push_back({reader.line, Fidelity::blocked_electrical_loss, error.reason});
    }
    return result;
}

std::string LegacyAsciiPcbImport::report_json() const {
    static constexpr const char* names[] = {"exact", "approximated_with_bounds", "unsupported_non_electrical",
                                            "blocked_electrical_loss"};
    string json =
        connectivity_verified ? "{\"connectivity_verified\":true" : "{\"connectivity_verified\":false";
    json += ",\"records\":[";
    for (auto& record : records) {
        if (json.back() != '[') json += ',';
        json += "{\"line\":" + to_string(record.line) + ",\"category\":\"" +
                names[static_cast<int>(record.fidelity)] + "\",\"detail\":\"";
        for (char c : record.detail) {
            if (c == '"' || c == '\\') json += '\\';
            json += c;
        }
        json += "\"}";
    }
    return json + "]}";
}
} // namespace kr
