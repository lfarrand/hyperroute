// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/smt_feeder_planner.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool valid(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

bool same(Vec2 a, Vec2 b) {
    return a.x == b.x && a.y == b.y;
}

const char* side_name(SmtSide side) {
    return side == SmtSide::Top ? "Top" : "Bottom";
}

int slots(const SmtLine& line) {
    require(!line.mpn.empty() && !line.package.empty(), "Missing MPN or package");
    switch (line.tape_width_mm) {
    case 0: return 0;
    case 8: case 12: return 1;
    case 16: case 24: return 2;
    case 32: return 3;
    default: throw std::invalid_argument("Unsupported tape width for " + line.mpn);
    }
}

// Compare pitches on the declared nanometre grid, never by rounding a head offset.
std::int64_t pitch_nm(double mm) {
    const double nm = mm * 1e6;
    require(nm >= 1 && nm <= 1e9 && std::abs(nm - std::round(nm)) < 1e-6,
            "Invalid head or slot pitch");
    return std::llround(nm);
}

Vec2 transform(Vec2 p, const SmtPanel& panel) {
    for (int i = 0; i < panel.quarter_turns; ++i) p = {p.y, -p.x};
    return p + panel.offset_mm;
}

struct Target {
    const SmtPart* part;
    std::size_t panel;
    Vec2 point;
    double angle;
};

using Identity = std::pair<std::size_t, std::string>;
using Targets = std::map<Identity, Target>;
using Setup = std::map<SmtLine, SmtStation>;
struct Demand {
    const SmtPart* part = nullptr;
    std::vector<Vec2> points;
    std::array<int, 2> counts{};
};

struct Input {
    Targets targets;
    std::map<SmtLine, Demand> demand;
    std::map<std::string, const SmtFeederBank*> banks;
    std::map<std::string, std::set<int>> occupied;
    Setup fixed;
};

void occupy(std::set<int>& used, int slot, int width, const SmtFeederBank& bank) {
    require(width > 0 && slot >= 0 && slot <= bank.slot_count - width,
            "Slot outside bank " + bank.name);
    for (int i = 0; i < width; ++i)
        require(used.insert(slot + i).second, "Feeder slot overlap in " + bank.name);
}

Vec2 pickup(const SmtFeederBank& bank, int slot) {
    return bank.origin_mm + Vec2{bank.slot_pitch_mm * slot, 0};
}

bool reachable(const SmtMachine& m, const Input& in, const SmtStation& station) {
    if (!m.reach_mm.contains(station.pickup_mm)) return false;
    if (station.width <= 1) return true;
    const auto& bank = *in.banks.at(station.bank);
    return m.reach_mm.contains(pickup(bank, station.slot + station.width - 1));
}

void check_marks(const std::vector<Vec2>& marks, const std::string& label, SmtAudit& audit,
                 bool global) {
    std::set<std::pair<double, double>> unique;
    for (auto p : marks) {
        require(valid(p), "Invalid fiducial for " + label);
        unique.emplace(p.x, p.y);
    }
    require(unique.size() >= 2, "Missing distinct " + label + " fiducials");
    if (!global) return;
    const auto first = marks.front();
    const auto second = *std::find_if(marks.begin(), marks.end(), [&](Vec2 p) { return !same(p, first); });
    for (auto p : marks)
        if (cross(second - first, p - first) != 0) return;
    audit.warnings.push_back(label + " prefers three non-collinear fiducials");
}

Input prepare(const SmtJob& job, SmtAudit& audit) {
    Input input;
    const auto& m = job.machine;
    require(m.gantry_heads >= 2 && m.gantry_heads <= 8 && !m.reach_mm.empty() &&
            valid({m.reach_mm.x0, m.reach_mm.y0}) && valid({m.reach_mm.x1, m.reach_mm.y1}),
            "Invalid head count or reach");
    pitch_nm(m.head_spacing_mm);
    require(std::isfinite(m.clearance_radius_mm) && m.clearance_radius_mm >= 0 &&
            std::isfinite(m.travel_mm_s) && m.travel_mm_s > 0 && m.pick_s >= 0 &&
            m.place_s > 0 && m.change_s >= 0 && std::isfinite(m.pick_s + m.place_s + m.change_s),
            "Invalid clearance or cycle timing");
    for (const auto& [name, p] : m.tray_zones)
        require(!name.empty() && valid(p) && m.reach_mm.contains(p), "Invalid tray zone " + name);
    for (const auto& bank : m.feeder_banks) {
        require(!bank.name.empty() && !m.tray_zones.contains(bank.name) &&
                input.banks.emplace(bank.name, &bank).second && bank.slot_count > 0 &&
                valid(bank.origin_mm) && valid(pickup(bank, bank.slot_count - 1)), "Invalid feeder bank " + bank.name);
        pitch_nm(bank.slot_pitch_mm);
        auto& used = input.occupied[bank.name];
        for (int slot : bank.blocked_slots) occupy(used, slot, 1, bank);
        for (const auto& r : bank.fixed) {
            const int width = slots(r.line);
            occupy(used, r.slot, width, bank);
            SmtStation station{r.line, bank.name, r.slot, width, pickup(bank, r.slot)};
            require(input.fixed.emplace(r.line, station).second, "Duplicate fixed feeder " + r.line.mpn);
        }
    }
    require(!job.panels.empty(), "Missing panel transform");
    for (const auto& panel : job.panels)
        require(valid(panel.offset_mm) && panel.quarter_turns >= 0 && panel.quarter_turns < 4,
                "Invalid panel transform");
    std::set<std::string> refs;
    std::set<SmtSide> sides;
    for (const auto& part : job.parts) {
        const auto& ref = part.reference;
        require(!ref.empty() && refs.insert(ref).second, "Empty or duplicate reference " + ref);
        if (part.dnp) continue;
        require(part.side == SmtSide::Top || part.side == SmtSide::Bottom, "Invalid side " + ref);
        sides.insert(part.side);
        require(!part.nozzle_class.empty() && m.nozzles.contains(part.nozzle_class) &&
                m.nozzles.at(part.nozzle_class) > 0, "Missing nozzle " + part.nozzle_class + " for " + ref);
        require(valid(part.board_mm) && std::isfinite(part.rotation_deg) &&
                std::isfinite(part.height_mm) && part.height_mm > 0 &&
                (!slots(part.line) || (part.tape_pitch_mm > 0 && std::isfinite(part.tape_pitch_mm))),
                "Invalid geometry or tape pitch for " + ref);
        auto package = part.line.package;
        for (auto& c : package)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (package.find("BGA") != std::string::npos || package.find("QFP") != std::string::npos) {
            require(std::isfinite(part.lead_pitch_mm) && part.lead_pitch_mm > 0, "Missing lead pitch " + ref);
            if (part.lead_pitch_mm <= 0.5) check_marks(part.local_fiducials_mm, "local " + ref, audit, false);
        }
        auto& line = input.demand[part.line];
        if (!line.part) line.part = &part;
        require(line.part->nozzle_class == part.nozzle_class && line.part->tape_pitch_mm == part.tape_pitch_mm,
                "Inconsistent feeder data for " + ref);
        for (std::size_t i = 0; i < job.panels.size(); ++i) {
            const auto& panel = job.panels[i];
            Vec2 point = transform(part.board_mm, panel);
            require(valid(point) && m.reach_mm.contains(point), "Placement beyond head reach " + ref);
            double angle = std::fmod(part.rotation_deg + 90 * panel.quarter_turns, 360.0);
            if (angle < 0) angle += 360;
            input.targets.emplace(Identity{i, ref}, Target{&part, i, point, angle});
        }
    }
    for (auto side : sides) {
        std::string label = std::string(side_name(side)) + " global";
        require(job.global_fiducials_mm.contains(side), "Missing " + label + " fiducials");
        check_marks(job.global_fiducials_mm.at(side), label, audit, true);
    }
    audit.expected = input.targets.size();
    for (const auto& [id, t] : input.targets) {
        auto& line = input.demand.at(t.part->line);
        line.points.push_back(t.point);
        ++line.counts[static_cast<int>(t.part->side)];
    }
    return input;
}

// Head separation in pitches. Trays and different banks never gang together.
int separation(const SmtMachine& m, const Input& in, const SmtStation& a, const SmtStation& b) {
    if (!a.width || a.bank != b.bank) return -1;
    const auto distance = std::abs(a.slot - b.slot) * pitch_nm(in.banks.at(a.bank)->slot_pitch_mm);
    const auto pitch = pitch_nm(m.head_spacing_mm);
    if (distance % pitch || distance >= m.gantry_heads * pitch) return -1;
    return static_cast<int>(distance / pitch);
}

using Score = std::pair<std::int64_t, double>;

Score score(const SmtMachine& m, const Input& in, const Setup& setup, const SmtStation& station) {
    const auto& line = in.demand.at(station.line);
    Score cost{};
    for (auto point : line.points) cost.second += norm(point - station.pickup_mm);
    if (m.nozzles.at(line.part->nozzle_class) < 2) return cost;
    for (const auto& [key, other] : setup) {
        auto it = in.demand.find(key);
        if (it == in.demand.end() || it->second.part->nozzle_class != line.part->nozzle_class ||
            separation(m, in, station, other) < 1) continue;
        for (int side : {0, 1}) cost.first -= std::min(line.counts[side], it->second.counts[side]);
    }
    return cost;
}

// A free run of length L can hold floor(L/2) doubles. A triple at its
// end costs one double in an odd run, two in an even run. Always take
// the cheaper end first (the parity then flips). Singles fill any holes.
bool fits(const std::map<std::string, std::set<int>>& free, std::array<int, 4> need) {
    int singles = 0, doubles = 0, triples = 0, odd = 0, pairs = 0;
    for (const auto& [name, slots_left] : free) {
        auto it = slots_left.begin();
        while (it != slots_left.end()) {
            const int start = *it;
            int length = 0;
            while (it != slots_left.end() && *it == start + length) {
                ++length;
                ++it;
            }
            singles += length;
            doubles += length / 2;
            triples += length / 3;
            if (length >= 3 && length % 2) {
                ++odd;
                length -= 3;
            }
            pairs += length / 6;
        }
    }
    const int cheap = std::min(odd, need[3]);
    const int remaining = need[3] - cheap;
    return singles >= need[1] + 2 * need[2] + 3 * need[3] && triples >= need[3] &&
           doubles >= need[2] + cheap + 2 * remaining - std::min(pairs, remaining / 2);
}

Setup allocate(const SmtMachine& m, const Input& in) {
    Setup setup = in.fixed;
    std::map<std::string, std::set<int>> free;
    for (const auto& [name, bank] : in.banks) {
        auto& available = free[name];
        const auto& reserved = in.occupied.at(name);
        for (int i = 0; i < bank->slot_count; ++i)
            if (!reserved.contains(i) && m.reach_mm.contains(pickup(*bank, i))) available.insert(i);
    }
    auto trays = m.tray_zones;
    std::array<int, 4> need{};
    std::vector<SmtLine> order;
    for (const auto& [key, line] : in.demand) {
        if (setup.contains(key)) {
            require(reachable(m, in, setup.at(key)), "Fixed feeder beyond head reach " + key.mpn);
            continue;
        }
        ++need[slots(key)];
        order.push_back(key);
    }
    require(std::size_t(need[0]) <= trays.size(), "Tray zone overflow");
    require(fits(free, need), "Feeder bank overflow or insufficient head reach");
    std::stable_sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
        return in.demand.at(a).points.size() > in.demand.at(b).points.size();
    });

    auto candidates = [&](const SmtLine& key) {
        std::vector<SmtStation> result;
        int width = slots(key);
        if (!width) {
            for (const auto& [name, p] : trays) result.push_back({key, name, 0, 0, p});
        } else {
            for (const auto& [name, available] : free)
                for (int i : available) {
                    if (width > in.banks.at(name)->slot_count - i) continue;
                    if (width >= 2 && !available.contains(i + 1)) continue;
                    if (width == 3 && !available.contains(i + 2)) continue;
                    result.push_back({key, name, i, width, pickup(*in.banks.at(name), i)});
                }
        }
        return result;
    };

    // Exhaust the small two-line case. Larger jobs rank each line against
    // the fixed and already allocated lines, preserving room for every width.
    if (order.size() == 2) {
        auto left = candidates(order[0]), right = candidates(order[1]);
        if (left.size() <= 128 && right.size() <= 128) {
            Score best{1, 0};
            Setup winner;
            for (const auto& a : left) {
                auto first = score(m, in, setup, a);
                setup.emplace(a.line, a);
                for (const auto& b : right) {
                    if (a.bank == b.bank && (!a.width ||
                        (a.slot < b.slot + b.width && b.slot < a.slot + a.width))) continue;
                    auto cost = score(m, in, setup, b);
                    cost.first += first.first;
                    cost.second += first.second;
                    if (cost >= best) continue;
                    best = cost;
                    winner = setup;
                    winner.emplace(b.line, b);
                }
                setup.erase(a.line);
            }
            require(!winner.empty(), "Feeder bank overflow");
            return winner;
        }
    }
    for (const auto& key : order) {
        --need[slots(key)];
        std::vector<std::pair<Score, SmtStation>> ranked;
        for (auto& station : candidates(key))
            ranked.emplace_back(score(m, in, setup, station), station);
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        for (const auto& [cost, s] : ranked) {
            if (!s.width) trays.erase(s.bank);
            else {
                auto& available = free.at(s.bank);
                for (int i = 0; i < s.width; ++i) available.erase(s.slot + i);
                if (!fits(free, need)) {
                    for (int i = 0; i < s.width; ++i) available.insert(s.slot + i);
                    continue;
                }
            }
            setup.emplace(key, s);
            break;
        }
        require(setup.contains(key), "Feeder bank overflow for " + key.mpn);
    }
    return setup;
}

Vec2 carriage(Vec2 point, int head, const SmtMachine& m) {
    return point - Vec2{head * m.head_spacing_mm, 0};
}

struct Move {
    const Target* target;
    int head;
    Vec2 destination;
};

// Only mutually ready parts enter the tour. Reversal cannot invert a
// height dependency. The last edge is open, as the next pick is undecided.
void refine(Vec2 start, std::vector<Move>& moves) {
    Vec2 p = start;
    for (auto it = moves.begin(); it != moves.end(); ++it) {
        auto next = std::min_element(it, moves.end(), [&](const Move& a, const Move& b) {
            return norm(p - a.destination) < norm(p - b.destination);
        });
        std::iter_swap(it, next);
        p = it->destination;
    }
    for (std::size_t i = 0; i < moves.size(); ++i) {
        const Vec2 before = i ? moves[i - 1].destination : start;
        for (std::size_t j = i + 1; j < moves.size(); ++j) {
            const Vec2 a = moves[i].destination, b = moves[j].destination;
            double old = norm(before - a), cost = norm(before - b);
            if (j + 1 < moves.size()) {
                old += norm(b - moves[j + 1].destination);
                cost += norm(a - moves[j + 1].destination);
            }
            if (cost < old) std::reverse(moves.begin() + i, moves.begin() + j + 1);
        }
    }
}

void sequence(const SmtMachine& m, const Input& in, const Setup& setup, SmtProgram& program) {
    // Precompute compatible heads once per feeder pair. During scheduling
    // only the ready queues of those (at most eight) feeders need inspection.
    std::map<SmtLine, std::map<int, SmtLine>> groups;
    for (const auto& [key, line] : in.demand) {
        const auto& anchor = setup.at(key);
        groups[key][0] = key;
        for (const auto& [other, demand] : in.demand) {
            const auto& feeder = setup.at(other);
            if (feeder.slot <= anchor.slot || demand.part->nozzle_class != line.part->nozzle_class) continue;
            const int head = separation(m, in, anchor, feeder);
            if (head > 0) groups[key][head] = other;
        }
    }
    std::size_t cycle = 0;
    for (auto side : {SmtSide::Top, SmtSide::Bottom}) {
        struct Node {
            const Target* t;
            int pending = 0;
            std::vector<Node*> after = {};
        };
        std::vector<Node> nodes;
        for (const auto& [id, t] : in.targets)
            if (t.part->side == side) nodes.push_back({&t});
        for (auto& a : nodes)
            for (auto& b : nodes)
                if (a.t->part->height_mm < b.t->part->height_mm &&
                    norm(a.t->point - b.t->point) <= m.clearance_radius_mm) {
                    a.after.push_back(&b);
                    ++b.pending;
                }
        using Priority = std::tuple<double, std::size_t, std::string>;
        std::map<SmtLine, std::map<Priority, Node*>> ready;
        auto release = [&](Node* node) {
            if (node->pending) return;
            const auto& t = *node->t;
            const auto& key = t.part->line;
            const double distance = norm(t.point - setup.at(key).pickup_mm);
            ready[key].emplace(Priority{distance, t.panel, t.part->reference}, node);
        };
        for (auto& node : nodes) release(&node);
        std::string current;
        Vec2 position{};
        while (!ready.empty()) {
            std::vector<Move> best;
            std::tuple<bool, int, double> rank{true, 0, 0};
            for (const auto& [key, queue] : ready) {
                const auto& anchor = setup.at(key);
                const auto& nozzle = queue.begin()->second->t->part->nozzle_class;
                const int capacity = std::min(m.gantry_heads, m.nozzles.at(nozzle));
                std::vector<Move> group;
                for (const auto& [head, other] : groups.at(key)) {
                    auto available = ready.find(other);
                    if (available == ready.end()) continue;
                    const auto* t = available->second.begin()->second->t;
                    group.push_back({t, head, carriage(t->point, head, m)});
                    if (static_cast<int>(group.size()) == capacity) break;
                }
                auto candidate = std::tuple{!current.empty() && current != nozzle,
                                            -static_cast<int>(group.size()), norm(position - anchor.pickup_mm)};
                if (candidate < rank) {
                    best = std::move(group);
                    rank = candidate;
                }
            }
            ++cycle;
            current = best.front().target->part->nozzle_class;
            refine(setup.at(best.front().target->part->line).pickup_mm, best);
            // Stage new arrivals until the whole pickup has been consumed.
            std::vector<Node*> released;
            for (const auto& move : best) {
                const auto& t = *move.target;
                const auto& p = *t.part;
                program.steps.push_back({cycle, t.panel, move.head, p.reference, side, p.line,
                                         p.board_mm, t.point, t.angle});
                position = move.destination;
                auto& queue = ready.at(p.line);
                Node* placed = queue.begin()->second;
                queue.erase(queue.begin());
                if (queue.empty()) ready.erase(p.line);
                for (auto* successor : placed->after)
                    if (--successor->pending == 0) released.push_back(successor);
            }
            for (auto* node : released) release(node);
        }
    }
}

Setup check_setup(const SmtMachine& m, Input& in, const SmtProgram& program) {
    Setup setup;
    std::set<std::string> trays;
    for (const auto& s : program.feeders) {
        require(setup.emplace(s.line, s).second, "Duplicate feeder " + s.line.mpn);
        require(s.width == slots(s.line), "Wrong feeder width " + s.line.mpn);
        if (in.fixed.contains(s.line)) {
            const auto& fixed = in.fixed.at(s.line);
            require(s.slot == fixed.slot && s.bank == fixed.bank && same(s.pickup_mm, fixed.pickup_mm),
                    "Moved fixed feeder " + s.line.mpn);
        } else {
            require(in.demand.contains(s.line), "Unexpected feeder " + s.line.mpn);
            if (!s.width) {
                require(m.tray_zones.contains(s.bank) && s.slot == 0 &&
                        same(s.pickup_mm, m.tray_zones.at(s.bank)) && trays.insert(s.bank).second,
                        "Invalid or overlapping tray " + s.bank);
            } else {
                require(in.banks.contains(s.bank), "Unknown feeder bank " + s.bank);
                const auto& bank = *in.banks.at(s.bank);
                occupy(in.occupied.at(s.bank), s.slot, s.width, bank);
                require(same(pickup(bank, s.slot), s.pickup_mm), "Wrong pickup " + s.line.mpn);
            }
        }
        if (in.demand.contains(s.line))
            require(reachable(m, in, s), "Pickup beyond head reach " + s.line.mpn);
    }
    for (const auto& [key, station] : in.fixed)
        require(setup.contains(key), "Missing fixed feeder " + key.mpn);
    for (const auto& [key, line] : in.demand)
        require(setup.contains(key), "Missing feeder " + key.mpn);
    return setup;
}

struct Run {
    Vec2 position{};
    std::string nozzle;
    std::size_t cycles = 0, changes = 0;
    double travel = 0;

    void move(Vec2 p) {
        travel += norm(p - position);
        position = p;
    }
    void pick(Vec2 point, const std::string& tool) {
        if (!nozzle.empty() && nozzle != tool) ++changes;
        nozzle = tool;
        ++cycles;
        move(point);
    }
    void home() {
        move({});
        nozzle.clear();
    }
    double seconds(const SmtMachine& m, std::size_t count) const {
        return travel / m.travel_mm_s + cycles * m.pick_s + count * m.place_s + changes * m.change_s;
    }
};

void replay(const SmtJob& job, const Input& in, const Setup& setup, const SmtProgram& program,
            SmtAudit& audit) {
    const auto& m = job.machine;
    Run actual, naive;
    std::set<Identity> seen;
    std::vector<const Target*> placed;
    SmtSide side = SmtSide::Top;
    std::set<int> heads;
    const SmtStation* anchor = nullptr;
    int first_head = 0;
    for (const auto& step : program.steps) {
        const auto& ref = step.reference;
        Identity id{step.panel, ref};
        require(in.targets.contains(id), "Unknown, DNP or invalid panel placement " + ref);
        require(seen.insert(id).second, "Duplicate placement " + ref);
        const auto& t = in.targets.at(id);
        const auto& part = *t.part;
        require(step.side == part.side && step.line == part.line && same(step.board_mm, part.board_mm) &&
                same(step.panel_mm, t.point) && step.rotation_deg == t.angle, "Placement mismatch " + ref);
        require(step.head >= 0 && step.head < m.gantry_heads, "Invalid head " + ref);
        const auto& station = setup.at(part.line);
        if (step.cycle == actual.cycles + 1) {
            if (side != step.side) {
                require(step.side == SmtSide::Bottom, "Side order violation " + ref);
                side = step.side;
                placed.clear();
                actual.home();
            }
            heads.clear();
            anchor = &station;
            first_head = step.head;
            actual.pick(carriage(station.pickup_mm, step.head, m), part.nozzle_class);
        } else {
            require(anchor && step.cycle == actual.cycles && step.side == side &&
                    part.nozzle_class == actual.nozzle, "Invalid pickup cycle " + ref);
            const int gap = separation(m, in, *anchor, station);
            require(gap > 0 && gap == std::abs(first_head - step.head) &&
                    (station.slot < anchor->slot) == (step.head < first_head),
                    "Gang pickup pitch mismatch " + ref);
            if (heads.size() == 1) ++audit.gang_picks;
        }
        require(heads.insert(step.head).second && heads.size() <= std::size_t(m.nozzles.at(actual.nozzle)),
                "Head or nozzle unavailable " + ref);
        for (const auto* prior : placed)
            if (prior->part->height_mm > part.height_mm &&
                norm(prior->point - t.point) <= m.clearance_radius_mm)
                throw std::invalid_argument("Z-height collision " + prior->part->reference + " before " + ref);
        actual.move(carriage(t.point, step.head, m));
        placed.push_back(&t);
        ++audit.placed;
    }
    actual.home();
    for (auto face : {SmtSide::Top, SmtSide::Bottom}) {
        for (const auto& [id, t] : in.targets) {
            if (t.part->side != face) continue;
            require(seen.contains(id), "Missing placement " + t.part->reference);
            naive.pick(setup.at(t.part->line).pickup_mm, t.part->nozzle_class);
            naive.move(t.point);
        }
        naive.home();
    }
    audit.cycles = actual.cycles;
    audit.nozzle_changes = actual.changes;
    audit.travel_mm = actual.travel;
    audit.naive_travel_mm = naive.travel;
    if (naive.travel > 0) audit.travel_savings_pct = 100 * (1 - actual.travel / naive.travel);
    const double seconds = actual.seconds(m, seen.size());
    audit.seconds_per_board = seconds / job.panels.size();
    audit.naive_seconds_per_board = naive.seconds(m, seen.size()) / job.panels.size();
    if (seconds > 0) audit.cph = 3600 * seen.size() / seconds;
    require(std::isfinite(audit.seconds_per_board + audit.naive_seconds_per_board + audit.cph +
                          audit.travel_savings_pct + actual.travel + naive.travel), "Invalid cycle estimate");
}

}  // namespace

SmtPlan SmtFeederSequencePlanner::plan(const SmtJob& job) {
    SmtPlan result;
    try {
        const auto input = prepare(job, result.audit);
        const auto setup = allocate(job.machine, input);
        for (const auto& [key, station] : setup) result.program.feeders.push_back(station);
        sequence(job.machine, input, setup, result.program);
        result.audit = verify(job, result.program);
        if (!result.audit.verified()) result.program = {};
    } catch (const std::invalid_argument& e) {
        result.audit.errors.push_back(e.what());
    }
    return result;
}

SmtAudit SmtFeederSequencePlanner::verify(const SmtJob& job, const SmtProgram& program) {
    SmtAudit audit;
    try {
        auto input = prepare(job, audit);
        const auto setup = check_setup(job.machine, input, program);
        replay(job, input, setup, program, audit);
    } catch (const std::invalid_argument& e) {
        audit.errors.push_back(e.what());
    }
    return audit;
}

namespace {

std::string quoted_field(const std::string& value, bool json) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c == '"') out += json ? "\\\"" : "\"\"";
        else if (json && c == '\\') out += "\\\\";
        else if (json && c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else out += static_cast<char>(c);
    }
    return out + '"';
}

// Build the two formats from the same ordered fields. CSV is a single
// rectangular table, with a record type and empty non-applicable cells.
struct Table {
    bool json;
    std::vector<std::string> columns;
    std::vector<std::map<std::string, std::string>> rows;

    void put(const std::string& key, std::string encoded) {
        if (std::find(columns.begin(), columns.end(), key) == columns.end()) columns.push_back(key);
        rows.back()[key] = std::move(encoded);
    }
    void field(const std::string& key, const std::string& value) {
        put(key, quoted_field(value, json));
    }
    template<class T>
    void number(const std::string& key, T value) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
        put(key, out.str());
    }
    void begin(const std::string& kind) {
        rows.emplace_back();
        field("record", kind);
    }
    std::string render() const {
        std::string out;
        if (json) out = "{\"records\":[";
        else {
            for (const auto& key : columns) out += (out.empty() ? "" : ",") + key;
            out += '\n';
        }
        for (const auto& row : rows) {
            if (json) out += &row == &rows.front() ? "{" : ",{";
            bool first = true;
            for (const auto& key : columns) {
                if (json && !row.contains(key)) continue;
                if (!first) out += ',';
                first = false;
                if (json) out += "\"" + key + "\":";
                if (row.contains(key)) out += row.at(key);
            }
            out += json ? '}' : '\n';
        }
        if (json) out += "]}\n";
        return out;
    }
};

std::string render_program(const SmtJob& job, const SmtProgram& program, bool json) {
    const auto audit = SmtFeederSequencePlanner::verify(job, program);
    if (!audit.verified()) throw std::invalid_argument(audit.errors.front());
    std::map<SmtLine, const SmtPart*> parts;
    std::map<std::string, double> heights;
    for (const auto& part : job.parts) {
        if (part.dnp) continue;
        parts.emplace(part.line, &part);
        heights.emplace(part.reference, part.height_mm);
    }
    Table out{json, {}, {}};
    std::map<SmtLine, std::size_t> ids;
    for (const auto& s : program.feeders) {
        out.begin("feeder");
        auto id = ids.size();
        ids.emplace(s.line, id);
        out.number("feeder", id);
        out.field("mpn", s.line.mpn);
        out.field("package", s.line.package);
        out.number("tape_width_mm", s.line.tape_width_mm);
        if (parts.contains(s.line)) {
            const auto& p = *parts.at(s.line);
            out.field("nozzle_class", p.nozzle_class);
            if (s.width) out.number("tape_pitch_mm", p.tape_pitch_mm);
        }
        out.field("bank", s.bank);
        out.number("slot", s.slot);
        out.number("slots", s.width);
        out.number("pickup_x_mm", s.pickup_mm.x);
        out.number("pickup_y_mm", s.pickup_mm.y);
    }
    for (const auto& s : program.steps) {
        out.begin("place");
        out.number("feeder", ids.at(s.line));
        out.number("cycle", s.cycle);
        out.number("head", s.head);
        out.number("panel", s.panel);
        out.field("reference", s.reference);
        out.field("side", side_name(s.side));
        out.number("board_x_mm", s.board_mm.x);
        out.number("board_y_mm", s.board_mm.y);
        out.number("panel_x_mm", s.panel_mm.x);
        out.number("panel_y_mm", s.panel_mm.y);
        out.number("rotation_deg", s.rotation_deg);
        out.number("height_mm", heights.at(s.reference));
    }
    for (const auto& warning : audit.warnings) {
        out.begin("warning");
        out.field("message", warning);
    }
    out.begin("audit");
    out.field("status", "verified");
    out.number("expected", audit.expected);
    out.number("placed", audit.placed);
    out.number("cycles", audit.cycles);
    out.number("gang_picks", audit.gang_picks);
    out.number("nozzle_changes", audit.nozzle_changes);
    out.number("travel_mm", audit.travel_mm);
    out.number("naive_travel_mm", audit.naive_travel_mm);
    out.number("travel_savings_pct", audit.travel_savings_pct);
    out.number("seconds_per_board", audit.seconds_per_board);
    out.number("naive_seconds_per_board", audit.naive_seconds_per_board);
    out.number("cph", audit.cph);
    return out.render();
}

}  // namespace

std::string SmtFeederSequencePlanner::json(const SmtJob& job, const SmtProgram& program) {
    return render_program(job, program, true);
}

std::string SmtFeederSequencePlanner::csv(const SmtJob& job, const SmtProgram& program) {
    return render_program(job, program, false);
}

}  // namespace kr
