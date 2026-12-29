// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rule_formula.hpp"

#include <array>
#include <cstdlib>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Value = RuleFormulaValue;
using Integer = std::int64_t;
using Text = std::string_view;

// Keep room for the sum of two signed terms and for decimal long division.
constexpr Integer kLimit = 1'000'000'000'000'000'000;
constexpr int kMaxDepth = 64;
constexpr std::size_t kMaxLine = 4096;

Integer product(Integer a, Integer b) {
    if (b && std::abs(a) > kLimit / std::abs(b)) throw std::runtime_error("numeric overflow");
    return a * b;
}

Value reduce(Integer n, Integer d) {
    if (std::abs(n) > kLimit) throw std::runtime_error("numeric overflow");
    const auto g = std::gcd(n, d);
    return {n / g, d / g};
}

Value multiply(Value a, Value b) {
    const auto g = std::gcd(a.numerator, b.denominator);
    const auto h = std::gcd(b.numerator, a.denominator);
    return {product(a.numerator / g, b.numerator / h), product(a.denominator / h, b.denominator / g)};
}

Value divide(Value a, Value b) {
    if (!b.numerator) throw std::runtime_error("division by zero");
    return multiply(a, {b.numerator < 0 ? -b.denominator : b.denominator, std::abs(b.numerator)});
}

Value add(Value a, Value b) {
    const auto g = std::gcd(a.denominator, b.denominator);
    return reduce(product(a.numerator, b.denominator / g) + product(b.numerator, a.denominator / g),
                  product(a.denominator, b.denominator / g));
}

// Exponents of length, time, voltage, current and copper weight. Frequency
// is inverse time. One mV per mA is one Ohm. Copper weight needs its own axis.
using Dimension = std::array<int, 5>;
struct Quantity {
    Value value;
    Dimension dimension;
};

Quantity unit(Text name) {
    static constexpr struct {
        Text name;
        Value scale;
        Dimension dimension;
    } units[] = {
        {"ratio", {1, 1}, {}},
        {"nm", {1, 1000}, {1}}, {"um", {1, 1}, {1}}, {"mm", {1000, 1}, {1}},
        {"cm", {10000, 1}, {1}}, {"mil", {127, 5}, {1}}, {"in", {25400, 1}, {1}},
        {"fs", {1, 1000000}, {0, 1}}, {"ps", {1, 1000}, {0, 1}}, {"ns", {1, 1}, {0, 1}},
        {"us", {1000, 1}, {0, 1}}, {"ms", {1000000, 1}, {0, 1}}, {"s", {1000000000, 1}, {0, 1}},
        {"Hz", {1, 1000000000}, {0, -1}}, {"kHz", {1, 1000000}, {0, -1}},
        {"MHz", {1, 1000}, {0, -1}}, {"GHz", {1, 1}, {0, -1}},
        {"mV", {1, 1}, {0, 0, 1}}, {"V", {1000, 1}, {0, 0, 1}},
        {"mA", {1, 1}, {0, 0, 0, 1}}, {"A", {1000, 1}, {0, 0, 0, 1}},
        {"mOhm", {1, 1000}, {0, 0, 1, -1}}, {"Ohm", {1, 1}, {0, 0, 1, -1}},
        {"kOhm", {1000, 1}, {0, 0, 1, -1}}, {"MOhm", {1000000, 1}, {0, 0, 1, -1}},
        {"mW", {1000, 1}, {0, 0, 1, 1}}, {"W", {1000000, 1}, {0, 0, 1, 1}},
        {"oz", {1, 1}, {0, 0, 0, 0, 1}},
    };
    for (const auto& u : units)
        if (name == u.name) return {u.scale, u.dimension};
    throw std::runtime_error("unknown unit " + std::string(name));
}

void compatible(Quantity a, Quantity b) {
    if (a.dimension != b.dimension) throw std::runtime_error("incompatible units");
}

bool less(Quantity a, Quantity b) {
    compatible(a, b);
    return add(a.value, {-b.value.numerator, b.value.denominator}).numerator < 0;
}

bool digit(char c) { return c >= '0' && c <= '9'; }

struct Reader {
    Text rest;

    char peek() {
        while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
        return rest.empty() ? '\0' : rest.front();
    }

    bool take(char c) {
        if (peek() != c) return false;
        rest.remove_prefix(1);
        return true;
    }

    void expect(char c) {
        if (!take(c)) throw std::runtime_error(std::string("expected ") + c);
    }

    void end() {
        peek();
        if (!rest.empty()) throw std::runtime_error("unexpected text");
    }

    Text word() {
        peek();
        const Text start = rest;
        while (!rest.empty()) {
            const char c = rest.front();
            if (!digit(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '_' && c != '.') break;
            rest.remove_prefix(1);
        }
        return start.substr(0, start.size() - rest.size());
    }

    // Read decimal digits directly. Locale, floating point and special values
    // such as infinity cannot affect the result.
    Value number() {
        Integer n = 0;
        int places = 0;
        bool point = false;
        bool digits = false;
        while (!rest.empty()) {
            const char c = rest.front();
            if (digit(c)) {
                n = product(n, 10) + (c - '0');
                digits = true;
                if (point) ++places;
            } else if (c == '.' && !point) {
                point = true;
            } else {
                break;
            }
            rest.remove_prefix(1);
        }
        if (!digits) throw std::runtime_error("expected a number");
        if (!rest.empty() && (rest.front() == 'e' || rest.front() == 'E')) {
            rest.remove_prefix(1);
            const bool negative = rest.starts_with('-');
            if (negative || rest.starts_with('+')) rest.remove_prefix(1);
            if (rest.empty() || !digit(rest.front())) throw std::runtime_error("invalid exponent");
            int exponent = 0;
            while (!rest.empty() && digit(rest.front())) {
                exponent = exponent * 10 + (rest.front() - '0');
                if (exponent > 18) throw std::runtime_error("exponent out of range");
                rest.remove_prefix(1);
            }
            places += negative ? exponent : -exponent;
        }
        Integer scale = 1;
        for (int i = 0; i < std::abs(places); ++i) scale = product(scale, 10);
        return places < 0 ? Value{product(n, scale), 1} : reduce(n, scale);
    }

    Quantity literal() {
        peek();
        const auto value = number();
        const Text suffix = word();
        auto q = unit(suffix.empty() ? "ratio" : suffix);
        q.value = multiply(value, q.value);
        return q;
    }
};

struct Row {
    Text unit_name;
    Text expression;
    std::optional<Quantity> floor;
    std::optional<Quantity> effective;
    bool active = false;
};

struct Evaluator {
    std::map<Text, Row> rows;
    std::vector<RuleFormulaStep> trace;
    Text current;  // Keep the innermost failing row for the diagnostic.

    void read(Text table) {
        if (table.size() > 1024 * 1024) throw std::runtime_error("table too large");
        while (!table.empty()) {
            const Text line = table.substr(0, table.find('\n'));
            table.remove_prefix(line.size() + (line.size() < table.size()));
            if (line.size() > kMaxLine) throw std::runtime_error("row too long");
            Reader r{line};
            if (r.rest.ends_with('\r')) r.rest.remove_suffix(1);
            const Text name = r.word();
            if (name.empty() && r.rest.empty()) continue;
            if (!(name.starts_with("class.") || name.starts_with("region.") || name.starts_with("path.")) ||
                name.ends_with('.') || name.find("..") != Text::npos)
                throw std::runtime_error("invalid scoped name " + std::string(name));
            current = name;
            const Text output = r.word();
            r.expect('=');
            current = {};
            r.peek();
            if (!rows.emplace(name, Row{output, r.rest, {}, {}}).second)
                throw std::runtime_error("ambiguous override " + std::string(name));
        }
        if (rows.empty()) throw std::runtime_error("empty formula table");
    }

    void protect(Text name, Text minimum) {
        auto it = rows.find(name);
        if (it == rows.end()) throw std::runtime_error("unknown floor target " + std::string(name));
        if (minimum.size() > kMaxLine) throw std::runtime_error("floor too long");
        current = name;
        Reader r{minimum};
        it->second.floor = r.literal();
        r.end();
        current = {};
    }

    Quantity resolve(Text name, int depth) {
        auto it = rows.find(name);
        if (it == rows.end()) throw std::runtime_error("unknown reference " + std::string(name));
        auto& row = it->second;
        if (row.effective) return *row.effective;
        if (row.active) throw std::runtime_error("cyclic reference " + std::string(name));
        const Text parent = std::exchange(current, name);
        row.active = true;
        const auto output = unit(row.unit_name);
        Reader r{row.expression};
        const auto calculated = expression(r, depth);
        r.end();
        compatible(calculated, output);
        auto effective = calculated;
        std::optional<Value> floor;
        if (row.floor) {
            if (less(calculated, *row.floor)) effective = *row.floor;
            floor = divide(row.floor->value, output.value);
        }
        trace.push_back({std::string(name), std::string(row.expression), std::string(row.unit_name),
                         divide(calculated.value, output.value), floor, divide(effective.value, output.value)});
        current = parent;
        row.active = false;
        row.effective = effective;
        return effective;
    }

    Quantity primary(Reader& r, int depth) {
        if (r.take('(')) {
            const auto q = expression(r, depth);
            r.expect(')');
            return q;
        }
        if (r.take('-')) {
            auto q = expression(r, depth, 3);
            q.value.numerator = -q.value.numerator;
            return q;
        }
        if (r.take('+')) return expression(r, depth, 3);
        if (digit(r.peek()) || r.peek() == '.') return r.literal();
        const Text name = r.word();
        if (name.empty()) throw std::runtime_error("expected a term");
        if (!r.take('(')) return resolve(name, depth);
        if (name != "min" && name != "max" && name != "clamp")
            throw std::runtime_error("unknown function " + std::string(name));
        auto a = expression(r, depth);
        r.expect(',');
        const auto b = expression(r, depth);
        if (name == "clamp") {
            r.expect(',');
            const auto c = expression(r, depth);
            if (less(c, b)) throw std::runtime_error("reversed clamp bounds");
            if (less(a, b)) a = b;
            if (less(c, a)) a = c;
        } else if (name == "min" ? less(b, a) : less(a, b)) {
            a = b;
        }
        r.expect(')');
        return a;
    }

    // Precedence climbing. Charge nested references to the same stack budget
    // as parentheses, unary signs, function calls and right operands.
    Quantity expression(Reader& r, int depth, int minimum = 1) {
        if (depth >= kMaxDepth) throw std::runtime_error("formula nesting too deep");
        auto a = primary(r, depth + 1);
        for (;;) {
            const char op = r.peek();
            const int precedence = op == '*' || op == '/' ? 2 : op == '+' || op == '-' ? 1 : 0;
            if (precedence < minimum) return a;
            r.rest.remove_prefix(1);
            auto b = expression(r, depth + 1, precedence + 1);
            if (precedence == 1) {
                compatible(a, b);
                if (op == '-') b.value.numerator = -b.value.numerator;
                a.value = add(a.value, b.value);
            } else {
                a.value = op == '*' ? multiply(a.value, b.value) : divide(a.value, b.value);
                for (std::size_t i = 0; i < a.dimension.size(); ++i)
                    a.dimension[i] += op == '*' ? b.dimension[i] : -b.dimension[i];
            }
        }
    }
};

}  // namespace

std::string RuleFormulaValue::text() const {
    if (denominator <= 0 || denominator > kLimit || numerator < -kLimit || numerator > kLimit)
        throw std::invalid_argument("invalid formula value");
    Integer d = denominator;
    while (d % 2 == 0) d /= 2;
    while (d % 5 == 0) d /= 5;
    if (d != 1) return std::to_string(numerator) + "/" + std::to_string(denominator);
    const auto magnitude = std::abs(numerator);
    std::string out = numerator < 0 ? "-" : "";
    out += std::to_string(magnitude / denominator);
    auto remainder = static_cast<std::uint64_t>(magnitude % denominator);
    if (remainder) out += '.';
    while (remainder) {
        remainder *= 10;
        out += static_cast<char>('0' + remainder / denominator);
        remainder %= denominator;
    }
    return out;
}

RuleFormulaResult evaluate_rule_formulas(
    Text table, const std::map<std::string, std::string>& native_floors) {
    Evaluator evaluator;
    try {
        evaluator.read(table);
        for (const auto& [name, floor] : native_floors) evaluator.protect(name, floor);
        for (const auto& [name, row] : evaluator.rows) evaluator.resolve(name, 0);
        return {std::move(evaluator.trace), {}};
    } catch (const std::runtime_error& error) {
        if (evaluator.current.empty()) return {{}, error.what()};
        return {{}, std::string(evaluator.current) + ": " + error.what()};
    }
}

}  // namespace kr
