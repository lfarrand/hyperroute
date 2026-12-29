// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_netlist_cert.hpp"

#include "kr/exact_geometry.hpp"
#include "gerber_drill.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <locale>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace kr {
namespace {

using I = std::int64_t;
using U = std::uint64_t;
using P = exact::Point;
using Result = GerberNetlistCertificate;
using V = Result::Verdict;
using Text = std::string_view;

void require(bool ok, const char* reason = "Unsupported or incomplete input") {
    if (!ok) throw std::invalid_argument(reason);
}

// Keep each coordinate in the proof within +/- 10^9 nm. Each scalar product
// then fits in 64 bits. Use four 32-bit limbs for a product of two squares.
constexpr I limit = 500000000;
using Wide = std::array<U, 2>;
Wide product(U x, U y) {
    constexpr U mask = 0xffffffff;
    const U a = x >> 32, b = x & mask, c = y >> 32, d = y & mask;
    const U middle = (b * d >> 32) + (a * d & mask) + (b * c & mask);
    return {a * c + (a * d >> 32) + (b * c >> 32) + (middle >> 32),
            (middle << 32) | (b * d & mask)};
}

I dot(P a, P b) { return a.x * b.x + a.y * b.y; }
P delta(P a, P b) { return {a.x - b.x, a.y - b.y}; }
P normal(P a, P b) { return {a.y - b.y, b.x - a.x}; }

struct Plane {
    P n;
    I k;
    bool strict = false;  // n.p > k. A clear operation removes its boundary.
};

struct Box {
    I left, bottom, right, top;
    bool empty() const { return left > right || bottom > top; }
    Box overlap(Box b) const {
        return {std::max(left, b.left), std::max(bottom, b.bottom),
                std::min(right, b.right), std::min(top, b.top)};
    }
    std::vector<P> corners() const {
        return {{left, bottom}, {right, bottom}, {right, top}, {left, top}};
    }
};

// The core is a segment (also for a flash), or a convex polygon.
// Each additional plane cuts the same convex atom.
struct Atom {
    std::vector<P> core;
    I r = 0;
    int layer = 0;  // A barrel has layer 0 and a closed interval of copper layers.
    std::string owner, pin;
    std::vector<Plane> planes;
    int first = 0, last = 0;

    bool spans(int index) const {
        return layer ? layer == index : first <= index && index <= last;
    }

    Box box() const {
        Box b{limit * 2, limit * 2, -limit * 2, -limit * 2};
        for (auto p : core) {
            b.left = std::min(b.left, p.x - r);
            b.right = std::max(b.right, p.x + r);
            b.bottom = std::min(b.bottom, p.y - r);
            b.top = std::max(b.top, p.y + r);
        }
        for (auto [n, k, strict] : planes) {
            if (n == P{1, 0}) b.left = std::max(b.left, k);
            if (n == P{-1, 0}) b.right = std::min(b.right, -k);
            if (n == P{0, 1}) b.bottom = std::max(b.bottom, k);
            if (n == P{0, -1}) b.top = std::min(b.top, -k);
        }
        return b;
    }

    bool contains(P p) const {
        for (auto [n, k, strict] : planes)
            if (dot(n, p) < k || (strict && dot(n, p) == k)) return false;
        return !r || exact::contact(core[0], core[1], p, r) != exact::Contact::Apart;
    }
};

std::vector<Plane> sides(const std::vector<P>& v) {
    require(v.size() >= 3 && v.size() <= 128);
    std::vector<Plane> out;
    for (std::size_t i = 0; i < v.size(); ++i) {
        auto n = normal(v[i], v[(i + 1) % v.size()]);
        const I g = std::gcd(n.x, n.y);
        require(g != 0);
        n = {n.x / g, n.y / g};
        I k = dot(n, v[i]);
        bool pos = false, neg = false;
        for (P p : v) {
            pos |= dot(n, p) > k;
            neg |= dot(n, p) < k;
        }
        require(pos != neg, "The polygon is not convex");
        if (neg) out.push_back({{-n.x, -n.y}, -k});
        else out.push_back({n, k});
    }
    return out;
}

// Test the support of the complete core and its radius. Do not round a
// square root. A clip can also give a tighter bound than the complete core.
I support(const Atom& a, P n) {
    I hi = dot(n, a.core.front());
    for (auto p : a.core) hi = std::max(hi, dot(n, p));
    return hi;
}

bool below(const Atom& a, P n, I k, bool equality) {
    const I gap = k - support(a, n);
    if (gap >= 0) {
        auto lhs = product(gap, gap), rhs = product(a.r * a.r, dot(n, n));
        if (lhs > rhs || (equality && lhs == rhs)) return true;
    }
    for (auto h : a.planes)
        if (h.n == P{-n.x, -n.y} && (-h.k < k || (-h.k == k && (equality || h.strict))))
            return true;
    return false;
}

void cut(std::vector<Atom>& copper, const std::vector<P>& polygon, int layer) {
    auto edges = sides(polygon);
    std::vector<Atom> next;
    for (auto& a : copper) {
        if (a.layer != layer || std::any_of(edges.begin(), edges.end(), [&](Plane h) {
                return below(a, h.n, h.k, false);
            })) {
            next.push_back(std::move(a));
            continue;
        }
        // The complement is the union of the open outer half-planes.
        for (auto [n, k, strict] : edges) {
            P rev{-n.x, -n.y};
            if (below(a, rev, -k, true)) continue;
            Atom part = a;
            part.planes.push_back({rev, -k, true});
            require(part.planes.size() <= 256 && next.size() < 2048, "Too many cuts");
            if (!part.box().empty()) next.push_back(std::move(part));
        }
    }
    copper.swap(next);
}

struct Bounds {
    std::vector<Atom> must, may;
    struct Hole { Box box; int first, last; };
    std::vector<Hole> holes;
    bool bracketed = false;
    void paint(Atom a, bool dark) {
        if (dark) {
            require(must.size() < 2048 && may.size() < 2048, "Too many atoms");
            must.push_back(a);
            may.push_back(std::move(a));
        } else if (!a.r) {
            cut(must, a.core, a.layer);
            cut(may, a.core, a.layer);
        } else {
            bracketed = true;
            // The outer box removes at least the clear stroke. The inner
            // rectangle removes only points inside the stroke.
            Box b = a.box();
            cut(must, b.corners(), a.layer);
            if (a.core[0].x == a.core[1].x && a.core[0].y != a.core[1].y) {
                b.bottom += a.r;
                b.top -= a.r;
            } else if (a.core[0].y == a.core[1].y && a.core[0].x != a.core[1].x) {
                b.left += a.r;
                b.right -= a.r;
            } else {
                const auto p = a.core.front();
                const I d = a.r / 2;
                if (!d) return;
                b = {p.x - d, p.y - d, p.x + d, p.y + d};
            }
            cut(may, b.corners(), a.layer);
        }
    }
};

I integer(Text s, I max = limit) {
    I x = 0;
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), x);
    require(ec == std::errc{} && end == s.data() + s.size() && x >= -max && x <= max,
            "Invalid integer or coordinate out of range");
    return x;
}

I mm(Text s) {
    bool neg = s.starts_with('-');
    if (neg || s.starts_with('+')) s.remove_prefix(1);
    auto pos = s.find('.');
    auto frac = pos == Text::npos ? Text{} : s.substr(pos + 1);
    auto whole = s.substr(0, pos);
    require((!whole.empty() || !frac.empty()) && frac.size() <= 6 &&
            whole.find_first_not_of("0123456789") == Text::npos &&
            frac.find_first_not_of("0123456789") == Text::npos);
    I x = whole.empty() ? 0 : integer(whole, 500);
    for (std::size_t i = 0; i < 6; ++i) x = 10 * x + (i < frac.size() ? frac[i] - '0' : 0);
    require(x <= limit);
    return neg ? -x : x;
}

I radius(Text s) {
    I width = mm(s);
    require(width > 0 && width % 2 == 0, "The radius must be positive and in whole nm");
    return width / 2;
}

std::string name(Text s) {
    require(!s.empty() && s.size() <= 160 &&
            s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.:+/-~()") == Text::npos);
    return std::string(s);
}

Text take(Text& s, char c) {
    auto i = s.find(c);
    auto head = s.substr(0, i);
    s.remove_prefix(i == Text::npos ? s.size() : i + 1);
    return head;
}

P position(Text& s, std::optional<P> last, bool drill = false) {
    P p = last.value_or(P{});
    bool x = s.starts_with('X');
    auto axis = [&]() {
        s.remove_prefix(1);
        auto n = s.find_first_not_of("0123456789-+.");
        auto token = s.substr(0, n);
        s.remove_prefix(token.size());
        if (drill) {
            require(token.find('.') != Text::npos, "Use decimal drill coordinates");
            return mm(token);
        }
        return integer(token);
    };
    if (x) p.x = axis();
    bool y = s.starts_with('Y');
    if (y) p.y = axis();
    require((x || y) && (last || (x && y)));
    return p;
}

struct Aperture {
    char type;
    I x, y;
};

struct Pin {
    int layer;
    P p;
    std::string ref, number, net;
};
struct DrillTool {
    I radius;
    Text plating;
    int line, attribute;
};
struct DrillHit {
    I tool;
    int line;
    P a, b;
};
struct DrillFile {
    std::string file;
    int manifest_line;
    detail::DrillHeader header;
    std::map<I, DrillTool> tools;
    std::vector<DrillHit> hits;
    bool manifest_span = false;
};
struct Design {
    std::vector<DrillFile> drills;
    Bounds copper;
    std::vector<Pin> pins;
    std::map<std::string, std::pair<std::string, std::string>> ties;
    std::optional<Box> outline;
    int layers = 0;
};

void plot(Design& d, Text text) {
    const int layer = ++d.layers;
    bool format = false, metric = false, dark = true, negative = false, started = false, region = false;
    std::optional<P> last;
    std::map<I, Aperture> tools;
    std::vector<P> path;
    std::string owner, pin;
    I tool = 0;
    auto paint = [&](std::vector<P> v, I r) {
        Atom a{std::move(v), r, layer, owner, pin, {}};
        if (!r) a.planes = sides(a.core);
        if (negative && !dark) {
            for (auto h : sides(d.outline->corners())) a.planes.push_back(h);
        }
        d.copper.paint(std::move(a), dark != negative);
    };
    auto start = [&] {
        require(metric && format);
        if (!started && negative) {
            require(d.outline.has_value(), "A negative plot needs a rectangular outline");
            auto v = d.outline->corners();
            d.copper.paint({v, 0, layer, {}, {}, sides(v)}, true);
        }
        started = true;
    };
    while (!text.empty()) {
        auto skip = text.find_first_not_of("% \t\r\n");
        require(skip != Text::npos && text.find('*') != Text::npos);
        text.remove_prefix(skip);
        auto s = take(text, '*');
        if (s.starts_with("G04 #@! ")) s.remove_prefix(Text("G04 #@! ").size());
        if (s.starts_with("TF.FileFunction")) {
            require(take(s, ',') == "TF.FileFunction" && take(s, ',') == "Copper" && s.starts_with('L') &&
                    integer(take(s, ',').substr(1)) == layer, "Conflicting copper layer index");
            continue;
        }
        if (s.starts_with("G04 ") || s.starts_with("TA.") || s.starts_with("TO.N,") ||
            s == "TD.AperFunction" ||
            (s.starts_with("TF.") && !s.starts_with("TF.FilePolarity"))) continue;
        if (s.starts_with("AM")) require(false, "Unsupported aperture macro");
        if (s == "FSLAX46Y46" || s == "FSLAX36Y36") { require(!started); format = true; continue; }
        if (s == "MOMM") { metric = true; continue; }
        if (s.starts_with("TF.FilePolarity,")) {
            require(!started && (s == "TF.FilePolarity,Negative" || s == "TF.FilePolarity,Positive"));
            negative = s.ends_with(",Negative");
            continue;
        }
        if (s.starts_with("ADD")) {
            s.remove_prefix(3);
            auto id = take(s, ',');
            require(id.size() >= 2 && !s.empty());
            char type = id.back();
            require(type == 'C' || type == 'R' || type == 'O', "Unsupported aperture macro");
            I x = radius(take(s, 'X'));
            I y = type == 'C' ? x : radius(s);
            I code = integer(id.substr(0, id.size() - 1));
            require(code >= 10 && (type != 'C' || s.empty()) && tools.emplace(code, Aperture{type, x, y}).second);
            continue;
        }
        if (s == "LPD" || s == "LPC") { require(!region); dark = s == "LPD"; continue; }
        if (s == "TD" || s == "TD.P" || s == "TD.C") {
            require(!region);
            owner.clear();
            pin.clear();
            continue;
        }
        if (s.starts_with("TO.P,") || s.starts_with("TO.C,")) {
            bool pad = s[3] == 'P';
            s.remove_prefix(5);
            auto ref = name(take(s, ','));
            require(!region && (pad || pin.empty() || owner == ref));
            owner = ref;
            if (pad) pin = name(take(s, ','));
            continue;
        }
        if (s == "G01" || s == "G75") continue;
        if (s == "M02") {
            start();
            require(!region && text.find_first_not_of(" \t\r\n") == Text::npos);
            return;
        }
        if (s.starts_with('D')) {
            tool = integer(s.substr(1));
            require(tools.contains(tool));
            continue;
        }
        start();
        if (s == "G36") { require(!region); region = true; continue; }
        if (s == "G37") {
            require(region && path.size() >= 4 && path.front() == path.back());
            path.pop_back();
            paint(path, 0);
            path.clear();
            region = false;
            continue;
        }
        if (s.starts_with("G01")) s.remove_prefix(3);
        P p = position(s, last);
        if (region) {
            require((path.empty() ? s == "D02" : s == "D01") && path.size() < 130);
            path.push_back(p);
        } else if (s != "D02") {
            require(tools.contains(tool));
            auto [type, x, y] = tools.at(tool);
            if (s == "D01") {
                require(last.has_value() && type == 'C');
                paint({*last, p}, x);
            } else {
                require(s == "D03");
                if (type == 'R') paint(Box{p.x - x, p.y - y, p.x + x, p.y + y}.corners(), 0);
                else {
                    P offset{std::max<I>(0, x - y), std::max<I>(0, y - x)};
                    paint({delta(p, offset), {p.x + offset.x, p.y + offset.y}}, std::min(x, y));
                }
            }
        }
        last = p;
    }
    require(false, "The plot has no end command");
}

void drills(DrillFile& file, Text text) {
    auto& header = file.header;
    I tool = 0;
    int line = 0;
    bool metric = false, body = false;
    enum class Route { Idle, Positioned, Down, Moved };
    Route route = Route::Idle;
    P start{}, end{};
    auto check_header = [&] {
        if (header.error) {
            line = header.error_line;
            throw std::invalid_argument(header.error);
        }
    };
    try {
        while (!text.empty()) {
            ++line;
            auto s = take(text, '\n');
            while (s.ends_with('\r') || s.ends_with(' ') || s.ends_with('\t')) s.remove_suffix(1);
            while (s.starts_with(' ') || s.starts_with('\t')) s.remove_prefix(1);
            if (line == 1) { require(s == "M48"); continue; }
            if (s.empty()) continue;
            if (s.starts_with(';')) {
                s.remove_prefix(1);
                while (s.starts_with(' ') || s.starts_with('\t')) s.remove_prefix(1);
                std::string comment(s);
                for (char& c : comment) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
                header.comment(comment, line, body);
                continue;
            }
            if (route != Route::Idle) {
                if (route == Route::Positioned) {
                    require(s == "M15", "Incomplete routed slot");
                    route = Route::Down;
                } else if (route == Route::Down) {
                    require(s.starts_with("G01"), "Incomplete routed slot");
                    s.remove_prefix(3);
                    end = position(s, {}, true);
                    require(s.empty() && start != end, "Invalid routed slot");
                    route = Route::Moved;
                } else {
                    require(s == "M16" || s == "M17", "Incomplete routed slot");
                    file.hits.push_back({tool, line, start, end});
                    route = Route::Idle;
                }
                continue;
            }
            if (s == "G90" || s == "G05" || (!body && s == "FMAT,2")) continue;
            if (s == "METRIC" || s == "METRIC,TZ" || s == "METRIC,LZ") {
                require(!body);
                metric = true;
                continue;
            }
            if (s == "%" || s == "M95") {
                header.finish();
                check_header();
                require(metric && !body);
                body = true;
                tool = 0;
                continue;
            }
            if (s == "M30") {
                check_header();
                require(body && text.find_first_not_of(" \t\r\n") == Text::npos);
                return;
            }
            if (s.starts_with('T')) {
                s.remove_prefix(1);
                if (body) {
                    tool = integer(s);
                    require(tool == 0 || file.tools.contains(tool), "Undefined drill tool");
                } else {
                    tool = integer(take(s, 'C'));
                    auto plating = header.define(line);
                    check_header();
                    require(tool > 0 && file.tools.size() < 2048 &&
                            file.tools.emplace(tool, DrillTool{radius(s), plating, line, header.attribute_line}).second,
                            "Invalid or duplicate drill tool");
                }
                continue;
            }
            require(body && file.tools.contains(tool) && file.hits.size() < 2048);
            if (s.starts_with("G00")) {
                s.remove_prefix(3);
                start = position(s, {}, true);
                require(s.empty());
                route = Route::Positioned;
                continue;
            }
            P a = position(s, {}, true), b = a;
            if (s.starts_with("G85")) {
                s.remove_prefix(3);
                b = position(s, {}, true);
                require(a != b, "Invalid slot");
            }
            require(s.empty());
            file.hits.push_back({tool, line, a, b});
        }
        require(false, "The drill file has no end command");
    } catch (const std::invalid_argument& error) {
        throw std::invalid_argument(file.file + " line " + std::to_string(line) + " tool T" +
                                    std::to_string(tool) + ": " + error.what());
    }
}

void apply_drills(Design& d) {
    for (const auto& file : d.drills) {
        auto& h = file.header;
        for (const auto& hit : file.hits) {
            auto& tool = file.tools.at(hit.tool);
            Atom hole{{hit.a, hit.b}, tool.radius, 0, {}, {}, {}, h.first, h.last};
            for (const auto& prev : d.copper.holes)
                require(prev.last < h.first || h.last < prev.first || prev.box.overlap(hole.box()).empty(),
                        "Overlapping drill bounds");
            require(d.copper.holes.size() < 2048);
            d.copper.holes.push_back({hole.box(), h.first, h.last});
            if (tool.plating == "pth") d.copper.paint(hole, true);
            else for (int i = h.first; i <= h.last; ++i) {
                hole.layer = i;
                d.copper.paint(hole, false);
            }
        }
    }
}

std::string load(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    auto n = stream.tellg();
    require(n > 0 && n <= 16000000, "Cannot read the file or the file is too large");
    std::string s(static_cast<std::size_t>(n), ' ');
    stream.seekg(0);
    require(static_cast<bool>(stream.read(s.data(), static_cast<std::streamsize>(s.size()))));
    return s;
}

template<class Reader>
Design parse(const std::string& manifest, Reader read) {
    Design d;
    std::istringstream input(manifest);
    std::string row;
    int row_number = 0;
    std::set<std::string> files;
    std::set<std::pair<std::string, std::string>> ids;
    while (std::getline(input, row)) {
        ++row_number;
        std::istringstream line(row);
        line.imbue(std::locale::classic());
        std::string cmd, a, b, c, x, y, z;
        if (!(line >> cmd) || cmd.starts_with('#')) continue;
        if (cmd == "outline") {
            require(!d.layers && !d.outline && (line >> a >> b >> x >> y));
            d.outline = Box{integer(a), integer(b), integer(x), integer(y)};
            require(!d.outline->empty());
        } else if (cmd == "pin") {
            require(static_cast<bool>(line >> z >> x >> y >> a >> b >> c));
            int layer = static_cast<int>(integer(z, d.layers));
            require(layer > 0 && ids.emplace(a, b).second && d.pins.size() < 512);
            d.pins.push_back({layer, {integer(x), integer(y)}, name(a), name(b), name(c)});
        } else if (cmd == "tie") {
            require((line >> a >> b >> c) && b != c && d.ties.emplace(name(a), std::pair{name(b), name(c)}).second);
        } else {
            require((line >> a) && name(a).find_first_of("/:") == std::string::npos &&
                    files.insert(a).second && files.size() <= 64);
            if (cmd == "layer") {
                require(d.drills.empty());
                plot(d, read(a));
            } else {
                require(d.layers && (cmd == "pth" || cmd == "npth" || cmd == "mixed"));
                DrillFile file{a, row_number, {d.layers}, {}, {}};
                auto& h = file.header;
                h.type = cmd == "mixed" ? "mixed" : cmd == "pth" ? "pth" : "npth";
                if (line >> b) {
                    file.manifest_span = true;
                    line >> c;
                    h.span(h.number(b), h.number(c), row_number);
                }
                drills(file, read(a));
                if (!h.first) { h.first = 1; h.last = d.layers; }
                d.drills.push_back(std::move(file));
            }
        }
        require(!(line >> a));
    }
    require(!d.pins.empty());
    apply_drills(d);
    require(!d.copper.bracketed || d.ties.empty(), "A net tie needs exact cuts");
    for (const auto& [ref, pair] : d.ties)
        require(ids.contains({ref, pair.first}) && ids.contains({ref, pair.second}));
    return d;
}

struct Groups {
    std::vector<std::size_t> parent;
    explicit Groups(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    std::size_t root(std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    }
    bool join(std::size_t a, std::size_t b) {
        a = root(a);
        b = root(b);
        if (a == b) return false;
        parent[b] = a;
        return true;
    }
};

std::ostream& operator<<(std::ostream& out, P p) {
    return out << '[' << p.x << ',' << p.y << ']';
}

void drill_json(std::ostream& out, const DrillFile& file) {
    auto& h = file.header;
    out << "{\"file\":\"" << file.file << "\",\"manifest\":" << file.manifest_line
        << ",\"type\":\"" << h.type << "\",\"span\":[" << h.first << ',' << h.last
        << "],\"manifest_span\":" << (file.manifest_span ? "true" : "false")
        << ",\"function_line\":" << h.function_line << ",\"type_line\":" << h.type_line
        << ",\"span_line\":" << h.span_line << ",\"tools\":[";
    bool first = true;
    for (const auto& [id, t] : file.tools) {
        if (!first) out << ',';
        first = false;
        out << "{\"tool\":" << id << ",\"line\":" << t.line << ",\"attribute\":" << t.attribute
            << ",\"plating\":\"" << t.plating << "\",\"radius\":" << t.radius << '}';
    }
    out << "],\"hits\":[";
    first = true;
    for (const auto& hit : file.hits) {
        if (!first) out << ',';
        first = false;
        out << "{\"tool\":" << hit.tool << ",\"line\":" << hit.line << ",\"core\":[" << hit.a << ',' << hit.b << "]}";
    }
    out << "]}";
}

void atom_json(std::ostream& out, const Atom& a) {
    out << "{\"layer\":" << a.layer;
    if (!a.layer) out << ",\"span\":[" << a.first << ',' << a.last << ']';
    out << ",\"owner\":\"" << a.owner << "\",\"pin\":\"" << a.pin
        << "\",\"radius\":" << a.r << ",\"core\":[";
    bool first = true;
    for (P p : a.core) {
        if (!first) out << ',';
        out << p;
        first = false;
    }
    out << "],\"planes\":[";
    first = true;
    for (auto h : a.planes) {
        if (!first) out << ',';
        out << '[' << h.n.x << ',' << h.n.y << ',' << h.k << ',' << h.strict << ']';
        first = false;
    }
    out << "]}";
}

std::optional<P> contact(const Atom& a, const Atom& b) {
    auto box = a.box().overlap(b.box());
    if (box.empty()) return {};
    auto points = box.corners();
    for (auto v : {&a, &b}) {
        points.insert(points.end(), v->core.begin(), v->core.end());
        if (v->r) {
            for (auto p : v->core) {
                points.push_back({p.x + v->r, p.y});
                points.push_back({p.x - v->r, p.y});
                points.push_back({p.x, p.y + v->r});
                points.push_back({p.x, p.y - v->r});
            }
        }
    }
    auto valid = [&](const Atom& v, P p) {
        return v.contains(p) && (v.layer || exact::contact(v.core[0], v.core[1], p, v.r) == exact::Contact::Tangent);
    };
    if (a.r && b.r && a.layer && b.layer) {
        for (auto p : a.core) for (auto q : b.core) {
            // Check both adjacent integers on each axis of the weighted centre.
            I x = (p.x * b.r + q.x * a.r) / (a.r + b.r);
            I y = (p.y * b.r + q.y * a.r) / (a.r + b.r);
            for (I dx = -1; dx <= 1; ++dx) for (I dy = -1; dy <= 1; ++dy)
                points.push_back({x + dx, y + dy});
        }
    }
    for (auto p : points) {
        if (valid(a, p) && valid(b, p)) return p;
    }
    for (I x : {box.left, (box.left + box.right) / 2, box.right})
        for (I y : {box.bottom, (box.bottom + box.top) / 2, box.top})
            if (valid(a, {x, y}) && valid(b, {x, y})) return P{x, y};
    return {};
}

// Give the verifier the normal of a separating plane. An absent
// integer witness alone cannot prove that two continuous shapes are apart.
std::optional<P> separation(const Atom& a, const Atom& b) {
    for (auto h : b.planes)
        if (below(a, h.n, h.k, h.strict)) return h.n;
    for (auto h : a.planes)
        if (below(b, h.n, h.k, h.strict)) return P{-h.n.x, -h.n.y};
    auto apart = [&](P n) {
        I gap = -support(b, {-n.x, -n.y}) - support(a, n);
        I r = a.r + b.r;
        return gap > 0 && product(gap, gap) > product(r * r, dot(n, n));
    };
    for (auto v : {&a, &b}) {
        P n = normal(v->core[0], v->core[1]);
        if (apart(n)) return n;
        n = {-n.x, -n.y};
        if (apart(n)) return n;
    }
    for (auto p : a.core) for (auto q : b.core)
        if (apart(delta(q, p))) return delta(q, p);
    return {};
}

struct Proof {
    std::vector<std::string> faults;
    std::string json;
};

std::string fault(Text kind, std::size_t i, std::size_t j, P a, P b) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"kind\":\"" << kind << "\",\"pins\":[" << i << ',' << j
        << "],\"nm\":[" << a << ',' << b << "]}";
    return out.str();
}

Proof prove(const Design& d, const std::vector<Atom>& atoms) {
    Proof proof;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"atoms\":[";
    const auto n = atoms.size();
    std::vector<bool> bridge(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (i) out << ',';
        atom_json(out, atoms[i]);
        bridge[i] = d.ties.contains(atoms[i].owner) && atoms[i].pin.empty();
    }
    out << "],\"pairs\":[";
    Groups groups(n);
    std::vector<std::pair<std::size_t, std::size_t>> links;
    bool first = true;
    auto pair = [&](std::size_t i, std::size_t j, char type, P p) {
        if (!first) out << ',';
        out << '[' << i << ',' << j << ",\"" << type << "\"," << p << ']';
        first = false;
    };
    for (std::size_t i = 0; i < n; ++i) for (std::size_t j = i + 1; j < n; ++j) {
        auto& a = atoms[i];
        auto& b = atoms[j];
        if (a.layer ? !b.spans(a.layer) : !a.spans(b.layer)) continue;
        if (a.box().overlap(b.box()).empty()) continue;  // The boxes give the separating axis.
        if (groups.root(i) == groups.root(j)) continue;
        auto p = contact(a, b);
        if (!p) {
            auto axis = separation(a, b);
            require(axis.has_value(), "No exact contact or separating plane");
            pair(i, j, 'S', *axis);
            continue;
        }
        if (bridge[i] != bridge[j]) {
            auto& link = bridge[i] ? a : b;
            auto& pad = bridge[i] ? b : a;
            auto pins = d.ties.at(link.owner);
            if (pad.owner == link.owner && (pad.pin == pins.first || pad.pin == pins.second)) {
                links.emplace_back(bridge[i] ? i : j, bridge[i] ? j : i);
                pair(i, j, 'T', *p);
                continue;
            }
        }
        groups.join(i, j);
        pair(i, j, 'C', *p);
    }
    out << "],\"anchors\":[";
    // Remove only the two local pad contacts of a complete, isolated tie.
    // Keep an external contact in the graph, even on another part of the tie.
    std::map<std::size_t, std::set<std::string>> owners, pads;
    for (std::size_t i = 0; i < n; ++i)
        owners[groups.root(i)].insert(bridge[i] ? atoms[i].owner : "");
    for (auto [link, pad] : links) pads[groups.root(link)].insert(atoms[pad].pin);
    std::vector<std::pair<std::size_t, std::size_t>> ordinary;
    for (auto [link, pad] : links) {
        auto id = groups.root(link);
        if (owners[id].size() != 1 || pads[id].size() != 2) ordinary.emplace_back(link, pad);
    }
    for (auto [link, pad] : ordinary) groups.join(link, pad);
    std::vector<std::size_t> roots;
    for (std::size_t i = 0; i < d.pins.size(); ++i) {
        auto& pin = d.pins[i];
        if (i) out << ',';
        std::size_t anchor = n;
        bool swap = false;
        for (std::size_t j = 0; j < n; ++j) {
            auto& a = atoms[j];
            if (a.layer != pin.layer || !a.contains(pin.p)) continue;
            if (!a.pin.empty() && (a.owner != pin.ref || a.pin != pin.number)) swap = true;
            if (!bridge[j]) anchor = j;
            else if (pin.ref != a.owner) swap = true;
        }
        for (auto edge : links) {
            auto pad = edge.second;
            const auto& a = atoms[pad];
            if (a.owner == pin.ref && a.pin == pin.number)
                require(anchor != n && groups.root(anchor) == groups.root(pad), "Unverified tie pad");
        }
        if (swap) proof.faults.push_back(fault("pin_swap", i, i, pin.p, pin.p));
        if (anchor == n) proof.faults.push_back(fault("open", i, i, pin.p, pin.p));
        roots.push_back(anchor == n ? n + i : groups.root(anchor));
        out << anchor;
    }
    for (std::size_t i = 0; i < roots.size(); ++i) for (std::size_t j = i + 1; j < roots.size(); ++j) {
        auto& a = d.pins[i];
        auto& b = d.pins[j];
        bool same = roots[i] == roots[j];
        if (same != (a.net == b.net))
            proof.faults.push_back(fault(same ? "short" : "open", i, j, a.p, b.p));
    }
    out << "]}";
    proof.json = out.str();
    return proof;
}

template<class Reader>
Result certify(const std::string& manifest, Reader read) {
    auto d = parse(manifest, read);
    auto must = prove(d, d.copper.must);
    auto may = d.copper.bracketed ? prove(d, d.copper.may) : must;
    require(must.faults == may.faults, "The copper bounds give different results");
    bool ok = must.faults.empty();
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"version\":1,\"verdict\":\"" << (ok ? "certified" : "failed")
        << "\",\"pins\":[";
    bool first = true;
    for (const auto& pin : d.pins) {
        if (!first) out << ',';
        out << '[' << pin.layer << ',' << pin.p << ",\"" << pin.ref << "\",\"" << pin.number
            << "\",\"" << pin.net << "\"]";
        first = false;
    }
    out << "],\"ties\":[";
    first = true;
    for (auto& [ref, t] : d.ties) {
        if (!first) out << ',';
        out << "[\"" << ref << "\",\"" << t.first << "\",\"" << t.second << "\"]";
        first = false;
    }
    out << "],\"drills\":[";
    first = true;
    for (const auto& file : d.drills) {
        if (!first) out << ',';
        first = false;
        drill_json(out, file);
    }
    out << "],\"must\":" << must.json << ",\"may\":" << may.json << ",\"faults\":[";
    first = true;
    for (auto& issue : must.faults) {
        if (!first) out << ',';
        out << issue;
        first = false;
    }
    out << "]}\n";
    return {ok ? V::Certified : V::Failed, out.str()};
}

Result unknown(const std::invalid_argument& error) {
    return {V::Inconclusive, std::string("{\"version\":1,\"verdict\":\"inconclusive\",\"reason\":\"") +
                             error.what() + "\"}\n"};
}
}  // namespace

GerberNetlistCertificate certify_gerber_netlist(const std::string& manifest,
                                                const std::map<std::string, std::string>& files) {
    try {
        return certify(manifest, [&](const std::string& file) -> const std::string& {
            require(files.contains(file), "Missing input file");
            return files.at(file);
        });
    } catch (const std::invalid_argument& e) {
        return unknown(e);
    }
}

GerberNetlistCertificate certify_gerber_netlist_file(const std::filesystem::path& manifest) {
    try {
        return certify(load(manifest), [&](const std::string& file) { return load(manifest.parent_path() / file); });
    } catch (const std::invalid_argument& e) {
        return unknown(e);
    }
}

}  // namespace kr
