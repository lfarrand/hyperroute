// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/interval_verify.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <compare>
#include <cstdint>
#include <limits>
#include <map>
#include <queue>
#include <stdexcept>
#include <vector>

namespace kr {
namespace {

using Int = std::int64_t;
using U = std::uint64_t;
using Json = detail::JsonValue;
constexpr Int top = std::numeric_limits<Int>::max();
constexpr Int bottom = std::numeric_limits<Int>::min();

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

void check_size(bool ok) {
    if (!ok) throw std::overflow_error("The result exceeds the integer range.");
}

Int add(Int a, Int b) {
    check_size(b >= 0 ? a <= top - b : a >= bottom - b);
    return a + b;
}

Int subtract(Int a, Int b) {
    check_size(b >= 0 ? a >= bottom + b : a <= top + b);
    return a - b;
}

// Use the same two words on MSVC and GCC. Each partial product has 32-bit factors.
struct Wide {
    U hi, lo;
    auto operator<=>(const Wide&) const = default;
};

Wide product(U a, U b) {
    constexpr U mask = 0xffffffff;
    const U low = (a & mask) * (b & mask);
    const U left = (a >> 32) * (b & mask) + (low >> 32);
    const U right = (b >> 32) * (a & mask) + (left & mask);
    return {(a >> 32) * (b >> 32) + (left >> 32) + (right >> 32),
            (right << 32) | (low & mask)};
}

Wide multiply(Wide a, U b) {
    const auto low = product(a.lo, b);
    const auto high = product(a.hi, b);
    check_size(high.hi == 0 && high.lo <= std::numeric_limits<U>::max() - low.hi);
    return {high.lo + low.hi, low.lo};
}

struct Interval {
    Int lo, hi;
    bool within(Interval limit) const { return lo >= limit.lo && hi <= limit.hi; }
    std::string json() const {
        return "[" + std::to_string(lo) + "," + std::to_string(hi) + "]";
    }
};

// Divide by a positive integer. Keep the remainder to round the two limits out.
// The carry represents bit 64 of the next partial dividend.
Interval divide(Wide n, U divisor, bool negative = false) {
    check_size(n.hi < divisor);
    U remainder = n.hi, q = 0;
    for (int bit = 63; bit >= 0; --bit) {
        const bool carry = (remainder >> 63) != 0;
        remainder = (remainder << 1) | ((n.lo >> bit) & 1);
        if (carry || remainder >= divisor) {
            remainder -= divisor;
            q |= U{1} << bit;
        }
    }
    if (negative && q == U{1} << 63 && !remainder) return {bottom, bottom};
    check_size(q <= static_cast<U>(top));
    const Int whole = static_cast<Int>(q);
    if (negative) return {subtract(-whole, remainder != 0), -whole};
    return {whole, add(whole, remainder != 0)};
}

Int number(const Json& value, Int minimum = bottom) {
    require(value.is_int && value.int_val >= minimum, "Supply an integer in the specified range.");
    return value.int_val;
}

const std::vector<Json>& array(const Json& value, std::size_t size = 0) {
    require(value.kind == Json::Kind::Array && (size == 0 || value.arr_val.size() == size),
            "Check the array and its length.");
    return value.arr_val;
}

Interval interval(const Json& value, Int minimum = bottom) {
    const auto& pair = array(value, 2);
    const Int lo = number(pair[0], minimum);
    return {lo, number(pair[1], lo)};
}

const Json& field(const Json& row, const char* name) {
    const auto it = row.obj_val.find(name);
    if (it == row.obj_val.end()) throw std::invalid_argument(std::string("Supply field ") + name);
    return it->second;
}

struct Result {
    bool passed;
    std::string fields;
};

Result bounded(Interval value, const Json& row) {
    return {value.within(interval(field(row, "limits"))), R"("bounds":)" + value.json()};
}

Result divider(const Json& row) {
    const auto vin = interval(field(row, "vin"));
    const auto r1 = interval(field(row, "r1"), 1);
    const auto r2 = interval(field(row, "r2"), 1);
    // For negative voltages the order of the resistance corners changes.
    Interval bounds{top, bottom};
    for (Int v : {vin.lo, vin.hi}) {
        const U magnitude = v < 0 ? U{0} - static_cast<U>(v) : static_cast<U>(v);
        for (Int a : {r1.lo, r1.hi}) {
            for (Int b : {r2.lo, r2.hi}) {
                const auto value = divide(product(magnitude, b), static_cast<U>(a) + b, v < 0);
                bounds.lo = std::min(bounds.lo, value.lo);
                bounds.hi = std::max(bounds.hi, value.hi);
            }
        }
    }
    return bounded(bounds, row);
}

Result impedance(const Json& row) {
    const Int width = number(field(row, "width"), 1);
    const Int etch = number(field(row, "etch"), 0);
    const Int first = width - etch, last = add(width, etch);
    const auto& table = array(field(row, "table"));
    require(table.size() >= 2, "Supply at least two impedance points.");
    Int x = 0, z = 0;
    Interval bounds{top, bottom};
    for (const auto& point : table) {
        const auto& pair = array(point, 2);
        const Int next = number(pair[0], 1), target = number(pair[1], 1);
        require(next > x, "Put widths in increasing order.");
        if (x == 0) {
            require(next <= first, "The first width is too large.");
        } else if (next >= first && x <= last) {
            // A linear segment has both extrema at its clipped ends. Include internal knots.
            for (Int w : {std::max(first, x), std::min(last, next)}) {
                const Int delta = target - z;
                const auto step = divide(product(w - x, delta < 0 ? -delta : delta), next - x, delta < 0);
                bounds.lo = std::min(bounds.lo, add(z, step.lo));
                bounds.hi = std::max(bounds.hi, add(z, step.hi));
            }
        }
        x = next;
        z = target;
    }
    require(x >= last, "The last width is too small.");
    return bounded(bounds, row);
}

Interval delay(const Json& path) {
    const auto& pair = array(path, 2);
    const auto length = interval(pair[0], 0), rate = interval(pair[1], 0);
    return {divide(product(length.lo, rate.lo), 1).lo, divide(product(length.hi, rate.hi), 1).hi};
}

Result timing(const Json& row) {
    const auto a = delay(field(row, "a")), b = delay(field(row, "b"));
    const auto limits = interval(field(row, "limits"));
    const auto skew_limits = interval(field(row, "skew"));
    const Interval skew{subtract(a.lo, b.hi), subtract(a.hi, b.lo)};
    return {a.within(limits) && b.within(limits) && skew.within(skew_limits),
            R"("a":)" + a.json() + R"(,"b":)" + b.json() + R"(,"skew":)" + skew.json()};
}

Result junction(const Json& row) {
    const auto ta = interval(field(row, "ta"));
    const auto vin = interval(field(row, "vin"), 0), vout = interval(field(row, "vout"), 0);
    const auto current = interval(field(row, "load"), 0), theta = interval(field(row, "theta"), 0);
    require(vin.lo >= vout.hi, "The input voltage must cover the output voltage at all corners.");
    // mV times mA gives microwatts. Divide by 1000 to get the rise in millikelvins.
    const auto rise = [](Int drop, Int load, Int resistance) {
        return divide(multiply(product(drop, load), resistance), 1000);
    };
    const Interval tj{add(ta.lo, rise(vin.lo - vout.hi, current.lo, theta.lo).lo),
                      add(ta.hi, rise(vin.hi - vout.lo, current.hi, theta.hi).hi)};
    return {tj.hi <= number(field(row, "max")), R"("bounds":)" + tj.json()};
}

Result dimensions(const Json& row) {
    const auto& terms = array(field(row, "terms"));
    require(!terms.empty(), "Supply at least one dimension.");
    Interval total{0, 0};
    for (const auto& term : terms) {
        const auto d = interval(term);
        total = {add(total.lo, d.lo), add(total.hi, d.hi)};
    }
    return bounded(total, row);
}

// Return the integer part of the length of the direction vector (dx, dy).
Int length(Int dx, Int dy) {
    const auto x = product(dx, dx), y = product(dy, dy);
    const U low = x.lo + y.lo;
    // Both components are nonnegative and at most 2^63 - 1.
    const Wide square{x.hi + y.hi + (low < x.lo), low};
    U lo = 0, hi = U{1} << 63;
    check_size(square < product(hi, hi));
    while (hi - lo > 1) {
        const U mid = (lo + hi) / 2;
        if (product(mid, mid) <= square) lo = mid;
        else hi = mid;
    }
    return static_cast<Int>(lo);
}

Result slot(const Json& row) {
    const auto x = interval(field(row, "x")), y = interval(field(row, "y"));
    const auto& a = array(field(row, "a"), 2);
    const auto& b = array(field(row, "b"), 2);
    const Int ax = number(a[0]), ay = number(a[1]), bx = number(b[0]), by = number(b[1]);
    require(x.lo < x.hi && y.lo < y.hi && ax <= x.lo && bx >= x.hi &&
            ay >= y.lo && ay <= y.hi && by >= y.lo && by <= y.hi,
            "Put the two points on opposite sides of the slot within its height.");
    const Int left = subtract(x.lo, ax), right = subtract(bx, x.hi);
    const Int width = subtract(x.hi, x.lo);
    // The projection of a surface path must go around one end of the open rectangle.
    const Int lower = add(length(left, subtract(ay, y.lo)), length(right, subtract(by, y.lo)));
    const Int upper = add(length(left, subtract(y.hi, ay)), length(right, subtract(y.hi, by)));
    const Int planar = add(width, std::min(lower, upper));
    // A diagonal path on a slot wall can change face and position at the same time.
    // Apply the triangle inequality to (projected length, change in height).
    const Int bound = length(planar, number(field(row, "thickness"), 0));
    return {bound >= number(field(row, "minimum"), 0), R"("lower_bound":)" + std::to_string(bound)};
}

struct Edge {
    std::string kind;
    Int a, b, x, y, capacity, flow = 0;

    Int other(Int node) const { return node == a ? b : a; }

    // The reverse residual can be twice the rated current. Use unsigned subtraction.
    U residual(Int node) const {
        return static_cast<U>(capacity) - static_cast<U>(node == a ? flow : -flow);
    }
};

Result rail(const Json& row) {
    const Int source = number(field(row, "source"), 0), sink = number(field(row, "sink"), 0);
    const Int load = number(field(row, "load"), 0);
    require(source != sink, "Use different source and sink nodes.");
    std::vector<Edge> edges;
    std::map<Int, std::vector<std::size_t>> adjacent;
    for (const auto& item : array(field(row, "edges"))) {
        const auto& e = array(item, 6);
        const auto& kind = e[0].str_val;
        require(kind == "track" || kind == "via" || kind == "pour", "Check the copper type.");
        const Int a = number(e[1], 0), b = number(e[2], 0);
        require(a != b, "An edge must connect two different nodes.");
        adjacent[a].push_back(edges.size());
        adjacent[b].push_back(edges.size());
        edges.push_back({kind, a, b, number(e[3]), number(e[4]), interval(e[5], 0).lo});
    }

    // Edmonds-Karp on undirected copper. Each physical edge has one signed current.
    std::map<Int, std::size_t> parent;
    Int total = 0;
    for (;;) {
        parent.clear();
        parent.emplace(source, edges.size());
        std::queue<Int> pending;
        pending.push(source);
        while (!pending.empty() && !parent.contains(sink)) {
            const Int node = pending.front();
            pending.pop();
            for (auto index : adjacent[node]) {
                const auto& edge = edges[index];
                const Int next = edge.other(node);
                if (edge.residual(node) && parent.emplace(next, index).second) pending.push(next);
            }
        }
        if (!parent.contains(sink)) break;
        Int step = top;
        for (Int v = sink; v != source;) {
            const auto& edge = edges[parent.at(v)];
            v = edge.other(v);
            const U room = edge.residual(v);
            if (room < static_cast<U>(step)) step = static_cast<Int>(room);
        }
        total = add(total, step);
        for (Int v = sink; v != source;) {
            auto& edge = edges[parent.at(v)];
            v = edge.other(v);
            edge.flow = v == edge.a ? add(edge.flow, step) : subtract(edge.flow, step);
        }
    }

    // Verify the flow and the cut independently before we give a result.
    Int capacity = 0;
    std::map<Int, Int> balance;
    std::string cut, flows;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& e = edges[i];
        if (e.flow < -e.capacity || e.flow > e.capacity) throw std::logic_error("Invalid edge current.");
        balance[e.a] = add(balance[e.a], e.flow);
        balance[e.b] = subtract(balance[e.b], e.flow);
        if (i) flows += ",";
        flows += std::to_string(e.flow);
        if (parent.contains(e.a) == parent.contains(e.b)) continue;
        capacity = add(capacity, e.capacity);
        if (!cut.empty()) cut += ",";
        cut += R"({"index":)" + std::to_string(i) + R"(,"kind":")" + e.kind +
               R"(","x":)" + std::to_string(e.x) + R"(,"y":)" + std::to_string(e.y) +
               R"(,"capacity":)" + std::to_string(e.capacity) + "}";
    }
    balance[source] = subtract(balance[source], total);
    balance[sink] = add(balance[sink], total);
    for (const auto& entry : balance)
        if (entry.second != 0) throw std::logic_error("The node currents do not balance.");
    if (capacity != total) throw std::logic_error("The cut does not match the flow.");
    return {total >= load, R"("max_flow":)" + std::to_string(total) + R"(,"flows":[)" + flows +
            R"(],"cut_capacity":)" + std::to_string(capacity) + R"(,"cut":[)" + cut +
            R"(],"shortfall":)" + std::to_string(std::max<Int>(0, load - total))};
}

Result evaluate(const Json& row, const std::string& kind) {
    struct Check {
        const char* name;
        std::size_t fields;
        Result (*check)(const Json&);
    };
    constexpr Check checks[] = {{"divider", 5, divider}, {"impedance", 5, impedance},
                                {"timing", 5, timing}, {"junction", 7, junction},
                                {"dimensions", 3, dimensions}, {"slot", 7, slot}, {"rail", 5, rail}};
    for (const auto& check : checks) {
        if (kind != check.name) continue;
        require(row.obj_val.size() == check.fields, "Check the number of fields.");
        return check.check(row);
    }
    throw std::invalid_argument("Unknown check type.");
}

}  // namespace

IntervalReport verify_intervals(std::string_view input) {
    Json document;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(document, error)) throw std::invalid_argument(error);
    const auto& rows = array(document);
    require(!rows.empty(), "Supply at least one check.");
    bool passed = true;
    std::string json = R"({"checks":[)";
    for (const auto& row : rows) {
        const auto& kind = field(row, "kind").str_val;
        const auto result = evaluate(row, kind);
        if (&row != &rows.front()) json += ",";
        json += R"({"kind":")" + kind + R"(",)" + result.fields +
                (result.passed ? R"(,"passed":true})" : R"(,"passed":false})");
        passed = passed && result.passed;
    }
    json += passed ? R"(],"passed":true})" : R"(],"passed":false})";
    return {passed, json + "\n"};
}

}  // namespace kr
