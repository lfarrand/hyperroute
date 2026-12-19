// Offline probe for the item 94 defaults. No search, negotiation or route output.
#include "kr/dsn_reader.hpp"
#include "kr/ses_reader.hpp"
#include "obstacles.hpp"

#include <iomanip>
#include <map>
#include <set>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kr;
using detail::StaticChecker;

struct Exit {
    int layer = -1;
    Vec2 a{}, b{};
    double width = 0;
    explicit operator bool() const { return layer >= 0; }
};

Box bounds(const Pad& pad, int layer) {
    Box box;
    for (const auto& c : pad.copper)
        if (c.layer == -1 || c.layer == layer) box.add(c.shape.bbox());
    return box;
}

double distance(const Pad& pad, int layer, Vec2 p) {
    double d = 1e300;
    for (const auto& c : pad.copper)
        if (c.layer == -1 || c.layer == layer) d = std::min(d, dist_point_shape(p, c.shape));
    return d;
}

// Each ray contributes at most one bare witness on each layer. A net
// counts once on that witness even if several of its segments interfere.
struct Interference {
    const Board& board;
    const StaticChecker& frozen;
    int tested = 0, blocked = 0;
    std::map<std::string, int> hits;
    Exit first;
    std::set<std::string> first_nets;

    void check(int net, Exit e) {
        ++tested;
        std::vector<Violation> violations;
        frozen.check(net, e.layer, false, Shape::capsule(e.a, e.b, e.width / 2), 0, violations);
        std::set<std::string> names;
        for (const auto& v : violations) {
            if (v.net_a != net || v.net_b < 0 || v.net_b == net)
                throw std::runtime_error("unexpected conflict: " + v.what);
            names.insert(board.nets.at(v.net_b).name);
        }
        if (names.empty()) return;
        ++blocked;
        for (const auto& name : names) ++hits[name];
        if (!first) {
            first = e;
            first_nets = names;
        }
    }

    void print() const {
        std::cout << tested << '\t' << blocked << '\t';
        if (first)
            std::cout << board.layers.at(first.layer).name << '\t' << std::setprecision(17)
                      << first.a.x << '\t' << first.a.y << '\t' << first.b.x << '\t' << first.b.y;
        else std::cout << "\t\t\t\t";
        for (const auto& [name, count] : hits)
            std::cout << '\t' << name << '\t' << count << '\t' << first_nets.count(name);
        std::cout << '\n';
    }
};

// Find a witness, never infer a wall from a failed search. Start on copper.
// Check the entire capsule. Record a centre just past the rim separately.
Exit find_exit(const Board& board, const StaticChecker& checker, const Pad& pad,
               double width, double limit = 1e300, bool rim = false,
               Interference* survey = nullptr) {
    const double r = width / 2;
    const double beyond = (rim ? 0.0 : r) + 0.01;
    for (int l = 0; l < static_cast<int>(board.layers.size()); ++l) {
        const Box box = bounds(pad, l);
        if (box.empty()) continue;
        const double dx = box.x1 - box.x0, dy = box.y1 - box.y0;
        std::vector<Vec2> starts{pad.pos};
        for (int i = 0; i <= 8; ++i)
            for (int j = 0; j <= 8; ++j)
                starts.push_back({box.x0 + dx * i / 8, box.y0 + dy * j / 8});
        bool seen[64]{};
        for (Vec2 a : starts) {
            if (distance(pad, l, a) > 0 ||
                !checker.clear(pad.net, l, false, Shape::circle(a, r), 0)) continue;
            for (int i = 0; i < 64; ++i) {
                if (seen[i]) continue;
                Vec2 dir = rotate({1, 0}, i * (360.0 / 64));
                double lo = 0, hi = std::min(limit, dx + dy + width);
                if (distance(pad, l, a + dir * hi) < beyond) continue;
                while (hi - lo > 0.01) {
                    const double mid = (lo + hi) / 2;
                    if (distance(pad, l, a + dir * mid) < beyond) lo = mid;
                    else hi = mid;
                }
                const Vec2 b = a + dir * hi;
                if (!checker.clear(pad.net, l, false, Shape::capsule(a, b, r), 0)) continue;
                if (!survey) return {l, a, b, width};
                seen[i] = true;
                survey->check(pad.net, {l, a, b, width});
            }
        }
    }
    return {};
}

// A continuous exit must cross a boundary of a copper shape. For a pad
// with several shapes, also test interior seams. This can only weaken a proof.
double boundary(const Pad& pad, int layer, Vec2 p) {
    double d = 1e300;
    for (const auto& c : pad.copper) {
        if (c.layer != -1 && c.layer != layer) continue;
        const Shape& s = c.shape;
        if (!s.holes.empty()) return 0;  // no pruning on cut-outs
        if (s.kind == Shape::Kind::Polygon) d = std::min(d, dist_point_polyline_closed(p, s.pts));
        else if (s.kind == Shape::Kind::Circle) d = std::min(d, std::abs(norm(p - s.a) - s.r));
        else d = std::min(d, std::abs(dist_point_segment(p, s.a, s.b) - s.r));
    }
    return d;
}

// Distance is 1-Lipschitz. Discard boxes that miss the boundary. For any centre in
// the box, its track disk contains the centre disk of radius r - half diagonal.
// If that smaller disk fails clearance the entire box is blocked. A budget or
// precision limit leaves the box unresolved. Use only default, uniform rules.
bool covered(const Board& board, const StaticChecker& checker, const Pad& pad, int layer,
             double r, Box box, int& budget) {
    if (--budget < 0) return false;
    const Vec2 mid{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
    const double reach = norm(mid - Vec2{box.x0, box.y0}) + 1e-6;
    if (boundary(pad, layer, mid) > reach) return true;
    if (reach < r && (board.boundaries.empty() || board.inside_outline(mid)) &&
        !checker.clear(pad.net, layer, false, Shape::circle(mid, r - reach), 0)) return true;
    if (reach < 0.01) return false;
    for (auto x : {box.x0, box.x1})
        for (auto y : {box.y0, box.y1}) {
            Box child;
            child.add(mid);
            child.add(Vec2{x, y});
            if (!covered(board, checker, pad, layer, r, child, budget)) return false;
        }
    return true;
}

bool sealed(const Board& board, const StaticChecker& checker, const Pad& pad, double width) {
    bool found = false;
    const double r = width / 2;
    for (int l = 0; l < static_cast<int>(board.layers.size()); ++l) {
        const Box box = bounds(pad, l);
        if (box.empty()) continue;
        found = true;
        int budget = 20000;
        if (!covered(board, checker, pad, l, r, box, budget)) return false;
    }
    return found;
}

struct Result {
    std::string category, evidence;
    Exit stub;
};

Result audit(const Board& board, const StaticChecker& bare, const StaticChecker& frozen,
             const Pad& pad, bool no_terminal, double width, double narrow, double limit) {
    if (auto e = find_exit(board, frozen, pad, width))
        return {no_terminal ? "grid-only" : "other", "full-width", e};
    if (sealed(board, bare, pad, width)) {
        if (limit > 0 && narrow < width && narrow >= board.nets.at(pad.net).min_width) {
            if (auto e = find_exit(board, frozen, pad, narrow, limit))
                return {"neck-down", "full-width sealed", e};
            if (!sealed(board, bare, pad, narrow)) return {"other", "narrow unresolved", {}};
        }
        return {"walled", "static wall", {}};
    }
    // A removable track is not a permanent wall. Never offer this stub as a repair.
    if (auto e = find_exit(board, bare, pad, width))
        return {"other", "bare only", e};
    if (auto e = find_exit(board, frozen, pad, width, 1e300, true))
        return {"other", "rim", e};
    return {"other", "unresolved", {}};
}

// Keep all saved copper. Incremental import can reject or replace individual wires.
Board freeze(Board board, const SesData& ses) {
    // A claimable mask opening can have an owner in the session. Do not
    // offer any such opening as free space or use it to prove a static wall.
    for (auto& k : board.keepouts) k.claimable = false;
    for (const auto& w : ses.wires) {
        int n = board.net_index(w.net), l = board.layer_index(w.layer);
        if (n < 0 || l < 0 || w.width_um <= 0 || w.pts.size() < 2)
            throw std::runtime_error("unresolved wire " + w.net);
        board.fixed_wires.push_back({n, l, w.width_um, w.pts});
    }
    for (const auto& v : ses.vias) {
        const int n = board.net_index(v.net);
        auto it = std::find_if(board.vias.begin(), board.vias.end(),
                               [&](const auto& p) { return p.name == v.padstack; });
        if (n < 0 || it == board.vias.end()) throw std::runtime_error("unresolved via " + v.padstack);
        board.fixed_vias.push_back({n, static_cast<int>(it - board.vias.begin()), v.pos});
    }
    return board;
}

[[maybe_unused]] void probe(const Board& board, const SesData& ses, const RouterOptions& raw) {
    const auto opt = detail::with_margin(raw);
    const Board snapshot = freeze(board, ses);
    const Board control = freeze(board, {});  // Close the same mask openings in both copies.
    const StaticChecker bare(board, opt), frozen(snapshot, opt), closed(control, opt);
    double narrow = 1e300;
    for (const auto& net : board.nets) {
        if (net.pads.size() < 2) continue;
        int on = 0;
        for (int p : net.pads)
            if (board.pad_place(board.pads.at(p)) == PadPlace::OnBoard && ++on == 2) break;
        if (on == 2) narrow = std::min(narrow, net.width > 0 ? net.width : board.default_width);
    }
    const auto buses = cluster_buses(board);
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto split = line.find('\t');
        if (split == std::string::npos || split + 3 > line.size()) throw std::runtime_error("bad request");
        const int n = board.net_index(line.substr(0, split));
        const auto& net = board.nets.at(n);
        const Pad* target = nullptr;
        for (int index : net.pads) {
            const Pad& pad = board.pads.at(index);
            if (pad.ref + "-" + pad.pin != line.substr(split + 3)) continue;
            if (target) throw std::runtime_error("ambiguous pad " + line);
            target = &pad;
        }
        if (!target || target->net != n || target->copper.empty()) throw std::runtime_error("unknown pad " + line);
        const double width = net.width > 0 ? net.width : board.default_width;
        if (line[split + 1] == 'B') {
            Interference survey{board, frozen, 0, 0, {}, {}, {}};
            find_exit(board, closed, *target, width, 1e300, false, &survey);
            survey.print();
            continue;
        }
        for (const auto& cluster : buses.clusters)
            for (const auto& member : cluster.members)
                if (member.net_name == net.name)
                    for (const auto& peer : cluster.members)
                        if (peer.net_name != net.name) std::cout << peer.net_name << '\t';
        std::cout << "|\t";
        const auto result = audit(board, bare, frozen, *target, line[split + 1] == '1', width, narrow, opt.neckdown_um);
        std::cout << std::setprecision(17) << width << '\t' << narrow << '\t' << result.category << '\t'
                  << result.evidence << '\t';
        if (const auto& e = result.stub)
            std::cout << board.layers.at(e.layer).name << '\t' << e.width << '\t' << e.a.x << '\t' << e.a.y
                      << '\t' << e.b.x << '\t' << e.b.y;
        else std::cout << "\t\t\t\t\t";
        std::cout << '\n';
    }
}
}  // namespace

#ifndef PAD_ACCESS_TEST
int main(int argc, char** argv) try {
    if (argc < 3 || argc % 2 == 0) throw std::runtime_error("expected DSN SES and project rule pairs");
    kr::RouterOptions opt;
    for (int i = 3; i < argc; i += 2) {
        const std::string key = argv[i];
        double v = std::stod(argv[i + 1]);
        if (!kr::valid_length_um(v)) throw std::runtime_error("invalid rule value");
        if (key == "--edge-clearance-um") opt.edge_clearance_um = v;
        else if (key == "--min-clearance-um") opt.min_clearance_um = v;
        else if (key == "--hole-clearance-um") opt.hole_clearance_um = v;
        else if (key == "--hole-to-hole-um") opt.hole_to_hole_um = v;
        else throw std::runtime_error("unsupported project rule " + key);
    }
    probe(kr::read_dsn(kr::read_file(argv[1])), kr::read_ses_file(argv[2]), opt);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
