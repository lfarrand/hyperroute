// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/wide_bus_swizzle.hpp"

#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <iomanip>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
using namespace rule_json;
using Distance = std::int64_t;
using Assignment = std::vector<std::size_t>;
constexpr std::size_t positive = 0, negative = 1, mask = 2, data = 3, width = 11;

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument("wide bus: " + reason);
}

std::string id(const Value& value) {
    const auto& s = text(value);
    require(s.front() != ' ' && s.back() != ' ' &&
            std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127 || c == '"'; }),
            "invalid identifier");
    return s;
}

Distance limit(const Value& lane, const char* key, Distance minimum = 0) {
    const auto& v = get(lane, key, Kind::Number);
    require(v.is_int && v.int_val >= minimum && v.int_val <= 100000000, key);
    return v.int_val;
}

bool flag(const Value& obj, const char* key) {
    return obj.obj_val.contains(key) && get(obj, key, Kind::Bool).bool_val;
}

struct Point {
    Distance x, y;
};

Point position(const KiCadPad& pad) {
    const auto p = pad.position_um;
    require(std::abs(p.x) <= 100000000 && std::abs(p.y) <= 100000000, "invalid pad position");
    return {std::llround(p.x), std::llround(p.y)};
}

struct Pin {
    SwapPad pad;
    Point local, remote;
};

struct Lane {
    std::string group, bits;
    bool ecc, dbi;
    Distance offset, tolerance, skew;
    std::array<Pin, width> pins;
};

struct Bus {
    std::vector<Lane> lanes;
    bool reverse, move_ecc;
    SwapContract contract;
    std::map<SwapPad, std::size_t> index;

    const Pin& pin(std::size_t i) const { return lanes[i / width].pins[i % width]; }

    bool permits(std::size_t i, std::size_t j) const {
        const auto& a = lanes[i / width];
        const auto& b = lanes[j / width];
        if (a.group != b.group || a.ecc != b.ecc || (a.ecc && !move_ecc)) return i == j;
        const auto r = i % width, s = j % width;
        if (r < mask) return s < mask && (r == s || reverse);
        if (r == mask || s < data) return r == s;
        return a.bits[r - data] == b.bits[s - data];
    }
};

Bus parse_bus(const KiCadPcb& pcb, std::string_view json) {
    const auto root = parse(json, {"schema_version", "interface", "ref", "locked_pins", "lanes",
                                   "allow_ecc_swap", "allow_dqs_reversal"});
    const auto& protocol = text(root, "interface");
    require(protocol == "DDR4" || protocol == "DDR5" || protocol == "LPDDR5" || protocol == "HBM",
            "unknown interface");
    Bus bus;
    bus.reverse = flag(root, "allow_dqs_reversal");
    bus.move_ecc = flag(root, "allow_ecc_swap");
    auto& group = bus.contract.groups.emplace_back();
    group.name = protocol;
    group.ref = id(get(root, "ref", Kind::String));
    require(group.ref.find(':') == std::string::npos, "ambiguous reference");
    const auto* fp = pcb.find_footprint(group.ref);
    std::map<std::string, int> references;
    std::map<SwapPad, int> occurrences;
    for (const auto& device : pcb.footprints) {
        ++references[device.reference];
        for (const auto& pad : device.pads) ++occurrences[{device.reference, pad.pad_number}];
    }
    require(fp && !fp->locked && references[group.ref] == 1, "missing, repeated or locked reference");
    std::set<std::string> pads, nets;
    auto claim = [&](const Value& value) -> const KiCadPad& {
        const auto number = id(value);
        require(pads.insert(number).second && occurrences[{group.ref, number}] == 1,
                "missing or repeated pad " + number);
        return *pcb.find_pad(group.ref, number);
    };
    for (const auto& locked : get(root, "locked_pins", Kind::Array).arr_val) claim(locked);
    auto terminal = [&](const Value& pair) {
        require(pair.kind == Kind::Array && pair.arr_val.size() == 2, "expected [pad, net]");
        const auto& pad = claim(pair.arr_val[0]);
        const auto net = id(pair.arr_val[1]);
        const auto ends = pcb.pads_on_net(net);
        require(!pad.locked && pad.net_name == net && nets.insert(net).second && ends.size() == 2 &&
                !net.starts_with("unconnected-"), "invalid terminal " + net);
        const auto* remote = ends[0] == &pad ? ends[1] : ends[0];
        const auto& ref = remote->footprint_ref;
        require(!ref.empty() && !remote->pad_number.empty() && ref != group.ref && references[ref] == 1 &&
                occurrences[{ref, remote->pad_number}] == 1, "ambiguous remote terminal " + net);
        group.units.push_back({pad.pad_number, {{"pin", pad.pad_number}}, true, {}});
        return Pin{{group.ref, pad.pad_number}, position(pad), position(*remote)};
    };

    const auto& list = get(root, "lanes", Kind::Array).arr_val;
    require(!list.empty() && list.size() <= 16, "expected 1 to 16 lanes");
    std::map<std::string, std::tuple<bool, bool, std::string>> classes;
    for (const auto& item : list) {
        fields(item, {"group", "ecc", "bit_groups", "dq", "dqs_p", "dqs_n", "dm", "dbi",
                      "offset_um", "tolerance_um", "max_skew_um"});
        auto& lane = bus.lanes.emplace_back();
        lane.group = id(get(item, "group", Kind::String));
        lane.ecc = get(item, "ecc", Kind::Bool).bool_val;
        lane.dbi = item.obj_val.contains("dbi");
        require(lane.dbi != item.obj_val.contains("dm"), "specify either DM or DBI");
        lane.bits = text(item, "bit_groups");
        const auto& dq = get(item, "dq", Kind::Array).arr_val;
        require(dq.size() == 8 && lane.bits.size() == 8 && lane.bits.find_first_not_of("01234567") ==
                std::string::npos, "expected eight DQ terminals and group digits");
        const auto type = std::tuple(lane.ecc, lane.dbi, lane.bits);
        require(classes.emplace(lane.group, type).first->second == type, "incompatible lanes in one group");
        lane.offset = limit(item, "offset_um", -100000000);
        lane.tolerance = limit(item, "tolerance_um");
        lane.skew = limit(item, "max_skew_um");
        lane.pins[positive] = terminal(get(item, "dqs_p", Kind::Array));
        lane.pins[negative] = terminal(get(item, "dqs_n", Kind::Array));
        lane.pins[mask] = terminal(get(item, lane.dbi ? "dbi" : "dm", Kind::Array));
        for (std::size_t b = 0; b < dq.size(); ++b) lane.pins[data + b] = terminal(dq[b]);
    }
    std::sort(bus.lanes.begin(), bus.lanes.end(), [](const Lane& a, const Lane& b) {
        return a.pins[positive].pad < b.pins[positive].pad;
    });
    for (std::size_t i = 0; i < list.size() * width; ++i) bus.index.emplace(bus.pin(i).pad, i);
    return bus;
}

bool crosses(Point a, Point b, Point c, Point d) {
    auto side = [](Point p, Point q, Point r) {
        const auto det = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
        return (det > 0) - (det < 0);
    };
    return side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0;
}

struct Search {
    const Bus& bus;
    WideBusOptions options;
    WideBusResult result;
    Assignment current, best;
    std::vector<bool> used;
    std::vector<std::vector<Distance>> length;
    std::vector<Assignment> choices;
    std::vector<Distance> remaining;

    Search(const Bus& b, WideBusOptions settings)
        : bus(b), options(settings), current(bus.index.size()), used(current.size()),
          length(current.size(), std::vector<Distance>(current.size())), choices(current.size()),
          remaining(current.size() + 1) {
        require(options.threads >= 1 && options.threads <= 64 && options.node_limit > 0, "invalid search limits");
        std::iota(current.begin(), current.end(), 0);
        // Each worker writes separate rows. Only the serial search spends nodes.
        auto prepare = [&](unsigned worker) {
            for (std::size_t i = worker; i < current.size(); i += options.threads) {
                for (std::size_t j = 0; j < current.size(); ++j) {
                    if (!bus.permits(i, j)) continue;
                    const auto a = bus.pin(i).remote, p = bus.pin(j).local;
                    const auto x = a.x - p.x, y = a.y - p.y;
                    length[i][j] = options.euclidean ? std::llround(std::sqrt(static_cast<double>(x * x + y * y)))
                                                     : std::abs(x) + std::abs(y);
                    choices[i].push_back(j);
                }
            }
        };
        std::vector<std::future<void>> workers;
        for (unsigned t = 1; t < options.threads; ++t)
            workers.push_back(std::async(std::launch::async, prepare, t));
        prepare(0);
        for (auto& worker : workers) worker.get();

        // Ignore conflicts and crossings for a lower bound on the remaining cost.
        for (auto i = current.size(); i-- > 0;) {
            auto& row = choices[i];
            std::sort(row.begin(), row.end(), [&](auto a, auto c) {
                return std::tie(length[i][a], bus.pin(a).pad) < std::tie(length[i][c], bus.pin(c).pad);
            });
            remaining[i] = remaining[i + 1] + 2 * length[i][row.front()];
        }
        for (std::size_t i = 0; i < current.size(); ++i) extend(result.before, i);
        if (result.before.within_limits) {
            best = current;
            result.after = result.before;
        }
    }

    void extend(WideBusScore& score, std::size_t i) const {
        const auto base = i - i % width;
        const auto& lane = bus.lanes[i / width];
        const auto distance = length[i][current[i]];
        score.length_um += distance;
        if (i % width == negative) {
            const auto skew = std::abs(length[base][current[base]] - distance);
            score.within_limits &= skew <= lane.skew;
            score.twice_error_um += 2 * skew;
        } else if (i % width >= mask) {
            const auto error = std::abs(2 * (distance - lane.offset) - length[base][current[base]] -
                                        length[base + 1][current[base + 1]]);
            score.within_limits &= error <= 2 * lane.tolerance;
            score.twice_error_um += error;
        }
        for (std::size_t k = 0; k < i; ++k)
            score.crossings += crosses(bus.pin(i).remote, bus.pin(current[i]).local,
                                       bus.pin(k).remote, bus.pin(current[k]).local);
    }

    void visit(std::size_t i, WideBusScore score) {
        // Keep the original on ties. Then keep the first solution in canonical order.
        if (!best.empty() && score.cost() + remaining[i] >= result.after.cost()) return;
        if (i == current.size()) {
            result.after = score;
            best = current;
            return;
        }
        const auto base = i - i % width;
        for (const auto j : choices[i]) {
            if (used[j] || (i != base && j / width != current[base] / width)) continue;
            if (result.nodes == options.node_limit) {
                result.limit_reached = true;
                return;
            }
            ++result.nodes;
            current[i] = j;
            auto next = score;
            extend(next, i);
            if (!next.within_limits) continue;
            used[j] = true;
            visit(i + 1, next);
            used[j] = false;
            if (result.limit_reached) return;
        }
    }

    WideBusResult finish(const KiCadPcb& pcb, const std::vector<SwapMove>& moves) {
        const auto record = verify_swap_permutation(pcb, bus.contract, moves);
        if (!record.accepted) throw std::invalid_argument(record.refusals.front().message);
        std::iota(current.begin(), current.end(), 0);
        for (const auto& m : record.moves) current[bus.index.at(m.from)] = bus.index.at(m.to);
        result.after = {};
        for (std::size_t i = 0; i < current.size(); ++i) {
            require(bus.permits(i, current[i]), "forbidden role, bit group or byte group");
            require(current[i] / width == current[i - i % width] / width, "split byte lane");
            extend(result.after, i);
        }
        require(result.after.within_limits, "strobe limits exceeded");
        result.change = build_swap_change_record(pcb, record, &result.board_text, false);
        require(result.change.accepted, "inverse failed");

        // Item 501 needs a pin contract. Limit each group to one approved cycle.
        if (!record.moves.empty()) {
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << R"({"schema_version":1,"groups":[)";
            std::set<SwapPad> seen;
            for (const auto& m : record.moves) {
                if (seen.contains(m.from)) continue;
                if (!seen.empty()) out << ',';
                out << R"({"type":"pins","ref":)" << std::quoted(m.from.first)
                    << R"(,"name":"cycle)" << seen.size() << R"(","pins":[)";
                auto pad = m.from;
                do {
                    if (pad != m.from) out << ',';
                    out << std::quoted(pad.second);
                    seen.insert(pad);
                    pad = bus.pin(current[bus.index.at(pad)]).pad;
                } while (pad != m.from);
                out << "]}";
            }
            result.schematic_contract_json = out.str() + "]}";
        }
        return std::move(result);
    }
};
}  // namespace

WideBusResult optimize_wide_bus_swizzle(std::string_view board_text, std::string_view contract_json,
                                        WideBusOptions options) {
    const auto pcb = read_kicad_pcb(board_text);
    const auto bus = parse_bus(pcb, contract_json);
    Search search(bus, options);
    search.visit(0, {});
    require(!search.best.empty(), search.result.limit_reached ? "node limit without a solution" : "no legal assignment");
    std::vector<SwapMove> moves;
    for (std::size_t i = 0; i < search.best.size(); ++i)
        if (i != search.best[i]) moves.push_back({bus.pin(i).pad, bus.pin(search.best[i]).pad});
    return search.finish(pcb, moves);
}

WideBusResult verify_wide_bus_swizzle(std::string_view board_text, std::string_view contract_json,
                                      const std::vector<SwapMove>& moves, bool euclidean) {
    const auto pcb = read_kicad_pcb(board_text);
    const auto bus = parse_bus(pcb, contract_json);
    return Search(bus, {1, 1, euclidean}).finish(pcb, moves);
}
}  // namespace kr
