// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/trace_style_neck_report.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using exact::Point;
using Nm = std::int64_t;
constexpr Nm limit = 1'000'000'000'000;

bool valid(Point p) { return p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit; }

void validate(const TraceLayout& layout) {
    if (layout.clearance_nm < 0 || layout.clearance_nm > limit)
        throw std::invalid_argument("invalid clearance");
    for (const auto& s : layout.tracks)
        if (!valid(s.a) || !valid(s.b) || s.net < 0 || s.layer < 0 || s.width_nm <= 0 || s.width_nm > limit ||
            s.class_width_nm < 0 || s.class_width_nm > limit)
            throw std::invalid_argument("invalid track");
    for (const auto& o : layout.obstacles)
        if (!valid(o.a) || !valid(o.b) || o.width_nm < 0 || o.width_nm > limit || o.extra_clearance_nm < 0 ||
            o.extra_clearance_nm > limit)
            throw std::invalid_argument("invalid obstacle");
}

Point delta(Point a, Point b) { return {b.x - a.x, b.y - a.y}; }

Point twice(Point a) { return {2 * a.x, 2 * a.y}; }

int dot_sign(Point v, Point w) { return exact::orientation({}, {v.y, -v.x}, w); }

bool octilinear(Point v, Nm tol = 0) {
    auto x = std::abs(v.x), y = std::abs(v.y);
    return std::min({x, y, std::abs(x - y)}) <= tol;
}

bool shorter(Point a, Point b, Nm length) {
    return exact::contact(a, a, b, length) == exact::Contact::Inside;
}

// Work at twice scale to preserve half-nm radii. For disjoint segments
// a closest pair contains an endpoint, including parallel projections.
bool near(Point a, Point b, Point c, Point d, Nm diameter, bool inclusive = false) {
    if (exact::crossing(a, b, c, d) != exact::Crossing::Apart) return true;
    auto close = [&](Point u, Point v, Point p) {
        auto hit = exact::contact(twice(u), twice(v), twice(p), diameter);
        return hit == exact::Contact::Inside || (inclusive && hit == exact::Contact::Tangent);
    };
    return close(a, b, c) || close(a, b, d) || close(c, d, a) || close(c, d, b);
}

bool hits(const TraceSegment& s, const TraceObstacle& o, Nm gap, bool inclusive = false) {
    const auto diameter = s.width_nm + o.width_nm + 2 * gap;
    auto edge = [&](Point a, Point b) { return near(s.a, s.b, a, b, diameter, inclusive); };
    if (!o.rectangle) return edge(o.a, o.b);
    Point lo{std::min(o.a.x, o.b.x), std::min(o.a.y, o.b.y)};
    Point hi{std::max(o.a.x, o.b.x), std::max(o.a.y, o.b.y)};
    Point c{lo.x, hi.y}, d{hi.x, lo.y};
    return (lo.x <= s.a.x && s.a.x <= hi.x && lo.y <= s.a.y && s.a.y <= hi.y) || edge(lo, c) || edge(c, hi) ||
           edge(hi, d) || edge(d, lo);
}

bool same_layer(const TraceSegment& s, const TraceObstacle& o) { return o.layer == -1 || o.layer == s.layer; }

// Visit each obstacle exactly once, including the latest committed edits.
template <class F> void foreign(const TraceLayout& layout, const TraceSegment& s, std::size_t from, F visit) {
    for (const auto& o : layout.obstacles)
        if (same_layer(s, o) && o.net != s.net) visit(o);
    for (auto i = from; i < layout.tracks.size(); ++i) {
        const auto& t = layout.tracks[i];
        if (s.net != t.net && s.layer == t.layer) visit(TraceObstacle{t.a, t.b, t.net, t.layer, t.width_nm});
    }
}

std::size_t conflicts(const TraceLayout& layout, const TraceSegment& s, std::size_t from = 0) {
    std::size_t count = 0;
    foreign(layout, s, from, [&](const TraceObstacle& o) {
        if (hits(s, o, layout.clearance_nm + o.extra_clearance_nm)) ++count;
    });
    return count;
}

bool guarded(const TraceLayout& layout, int net, bool allow) {
    return !allow && std::any_of(layout.tracks.begin(), layout.tracks.end(), [&](const auto& t) {
        return net == t.net && (t.length_matched || t.tuned || t.diff_pair);
    });
}

TraceSegment piece(TraceSegment s, Point a, Point b) {
    s.contact_a &= a == s.a;
    s.contact_b &= b == s.b;
    s.a = a;
    s.b = b;
    return s;
}

TraceSegment contacts(const TraceLayout& layout, TraceSegment s) {
    for (const auto& o : layout.obstacles) {
        if (o.net != s.net || !same_layer(s, o)) continue;
        s.contact_a |= hits(piece(s, s.a, s.a), o, 0, true);
        s.contact_b |= hits(piece(s, s.b, s.b), o, 0, true);
    }
    return s;
}

// Return the ceiling for display. The comparison itself is exact.
Nm length_ceil(Point a, Point b) {
    Nm lo = 0, hi = 4 * limit;
    while (lo < hi) {
        auto mid = std::midpoint(lo, hi);
        if (exact::contact(a, a, b, mid) == exact::Contact::Apart)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

bool preserves_contacts(const TraceLayout& layout, std::size_t index, const TraceSegment& first,
                        const TraceSegment& last) {
    const auto& s = layout.tracks[index];
    for (const auto& o : layout.obstacles) {
        if (same_layer(s, o) && o.net == s.net && hits(s, o, 0, true) && !hits(first, o, 0, true) &&
            !hits(last, o, 0, true))
            return false;
    }
    for (const auto& t : layout.tracks) {
        if (&s == &t || s.net != t.net || s.layer != t.layer) continue;
        for (auto joint : {t.a, t.b}) {
            auto away = delta(joint, joint == t.a ? t.b : t.a);
            if ((joint == s.a && dot_sign(away, delta(joint, first.b)) > 0) ||
                (joint == s.b && dot_sign(away, delta(joint, last.a)) > 0))
                return false;
        }
        // Reject edits at unsplit T junctions and incidental interior contacts.
        if (t.a != s.a && t.a != s.b && t.b != s.a && t.b != s.b &&
            (near(s.a, s.b, t.a, t.b, s.width_nm + t.width_nm, true) ||
             near(first.a, first.b, t.a, t.b, s.width_nm + t.width_nm, true) ||
             near(last.a, last.b, t.a, t.b, s.width_nm + t.width_nm, true)))
            return false;
    }
    return true;
}
} // namespace

std::size_t trace_clearance_violations(const TraceLayout& layout) {
    validate(layout);
    std::size_t n = 0;
    for (std::size_t i = 0; i < layout.tracks.size(); ++i)
        n += conflicts(layout, layout.tracks[i], i + 1);
    return n;
}

Nm parse_max_neck_mm(std::string_view mm) {
    Nm value = 0;
    int fraction = -1;
    bool digits = false;
    for (auto c : mm) {
        if (c == '.' && fraction < 0) {
            fraction = 0;
            continue;
        }
        if (c < '0' || c > '9' || value > limit || fraction == 6)
            throw std::invalid_argument("expected decimal mm with at most six fractional digits");
        digits = true;
        value = value * 10 + (c - '0');
        if (fraction >= 0) ++fraction;
    }
    for (int n = std::max(0, fraction); n < 6 && value <= limit; ++n)
        value *= 10;
    if (!digits || value > limit) throw std::invalid_argument("invalid neck length");
    return value;
}

NeckReport split_and_widen_necks(TraceLayout& layout, Nm cap, bool allow) {
    validate(layout);
    if (cap < 0) throw std::invalid_argument("negative neck limit");
    NeckReport report;
    for (std::size_t i = 0, original = 0; i < layout.tracks.size(); ++i, ++original) {
        auto s = contacts(layout, layout.tracks[i]);
        if ((!s.contact_a && !s.contact_b) || s.width_nm >= s.class_width_nm || s.a == s.b ||
            guarded(layout, s.net, allow))
            continue;
        auto v = delta(s.a, s.b);
        const Nm steps = std::gcd(v.x, v.y);
        auto at = [&](Nm k) { return Point{s.a.x + (v.x / steps) * k, s.a.y + (v.y / steps) * k}; };
        auto trunk = [&](Nm l, Nm r) {
            auto t = piece(s, at(l), at(r));
            t.width_nm = s.class_width_nm;
            return t;
        };
        // Each inflated primitive is convex. Its forbidden lattice edges
        // form one interval, even when the obstacle falls between samples.
        // Binary search nested prefixes/suffixes for its exact endpoints.
        std::vector<std::pair<Nm, Nm>> blocked;
        foreign(layout, s, 0, [&](const TraceObstacle& o) {
            auto collides = [&](Nm l, Nm r) {
                return hits(trunk(l, r), o, layout.clearance_nm + o.extra_clearance_nm);
            };
            if (!collides(0, steps)) return;
            auto safe_extent = [&](bool reverse) {
                Nm lo = 0, hi = steps;
                while (hi - lo > 1) {
                    auto mid = std::midpoint(lo, hi);
                    if (reverse ? collides(steps - mid, steps) : collides(0, mid))
                        hi = mid;
                    else
                        lo = mid;
                }
                return lo;
            };
            blocked.emplace_back(safe_extent(false), steps - safe_extent(true));
        });
        std::sort(blocked.begin(), blocked.end());
        // A single exit requires a clear trunk through the other endpoint.
        // For two exits minimize the longer neck, then prefer more wide copper.
        Nm left = s.contact_a ? steps : 0, right = left, cursor = 0;
        auto consider = [&](Nm end) {
            if (end <= cursor || (!s.contact_a && cursor) || (!s.contact_b && end != steps)) return;
            auto score = [&](Nm a, Nm b) { return std::pair{std::max(a, steps - b), a - b}; };
            if (score(cursor, end) < score(left, right)) {
                left = cursor;
                right = end;
            }
        };
        for (auto [a, b] : blocked) {
            consider(a);
            cursor = std::max(cursor, b);
        }
        consider(steps);
        auto check = [&](Point exit, Point end) {
            auto required = length_ceil(exit, end);
            if (required > cap) report.excessive.push_back({original, exit, end, required, cap});
            return required <= cap;
        };
        bool start_ok = !s.contact_a || check(s.a, left == right ? s.b : at(left));
        bool end_ok = !s.contact_b || check(s.b, left == right ? s.a : at(right));
        if (!start_ok || !end_ok || left >= right) continue;
        std::vector<TraceSegment> parts;
        if (left) parts.push_back(piece(s, s.a, at(left)));
        parts.push_back(trunk(left, right));
        if (right < steps) parts.push_back(piece(s, at(right), s.b));
        layout.tracks.insert(layout.tracks.begin() + i + 1, parts.begin() + 1, parts.end());
        layout.tracks[i] = parts.front();
        i += parts.size() - 1;
        ++report.widened;
    }
    return report;
}

TraceStyleReport lint_trace_style(const TraceLayout& layout, TraceStyleOptions opt) {
    validate(layout);
    if (opt.min_segment_length_nm < 0 || opt.stair_leg_limit_nm < 0 || opt.tolerance_nm < 0)
        throw std::invalid_argument("negative style threshold");
    TraceStyleReport out;
    std::size_t run = 0;
    Point prev{}, older{};
    for (std::size_t i = 0; i < layout.tracks.size(); ++i) {
        auto s = contacts(layout, layout.tracks[i]);
        auto v = delta(s.a, s.b);
        if (!s.contact_a && !s.contact_b && shorter(s.a, s.b, opt.min_segment_length_nm))
            out.short_segments.push_back(i);
        if (!octilinear(v, opt.tolerance_nm)) out.off_angle.push_back(i);
        if (!octilinear(v) || v == Point{} ||
            exact::contact(s.a, s.a, s.b, opt.stair_leg_limit_nm) == exact::Contact::Apart) {
            run = 0;
            continue;
        }
        Point dir{(v.x > 0) - (v.x < 0), (v.y > 0) - (v.y < 0)};
        if (run && layout.tracks[i - 1].b == s.a && layout.tracks[i - 1].net == s.net &&
            layout.tracks[i - 1].layer == s.layer && dir != prev && dot_sign(prev, dir) >= 0) {
            run = run >= 2 && older == dir ? run + 1 : 2;
        } else
            run = 1;
        if (run == 3) out.stair_steps.push_back(i - 2);
        older = prev;
        prev = dir;
    }
    return out;
}

std::size_t cleanup_octilinear_doglegs(TraceLayout& layout, unsigned widths, bool allow) {
    validate(layout);
    std::size_t changed = 0;
    for (std::size_t i = 0; i < layout.tracks.size(); ++i) {
        auto s = layout.tracks[i];
        auto v = delta(s.a, s.b);
        if (octilinear(v) || guarded(layout, s.net, allow) || widths > 4 * limit / s.width_nm) continue;
        auto d = std::min(std::abs(v.x), std::abs(v.y));
        Point diag{v.x > 0 ? d : -d, v.y > 0 ? d : -d};
        for (auto mid : {Point{s.a.x + diag.x, s.a.y + diag.y}, Point{s.b.x - diag.x, s.b.y - diag.y}}) {
            auto first = piece(s, s.a, mid), last = piece(s, mid, s.b);
            if (shorter(s.a, mid, widths * s.width_nm) || shorter(mid, s.b, widths * s.width_nm) ||
                dot_sign(delta(mid, s.a), delta(mid, s.b)) > 0 || conflicts(layout, first) ||
                conflicts(layout, last) || !preserves_contacts(layout, i, first, last))
                continue;
            layout.tracks.insert(layout.tracks.begin() + i + 1, last);
            layout.tracks[i++] = first;
            ++changed;
            break;
        }
    }
    return changed;
}

std::string escape_pointer_token(std::string_view token) {
    std::string out;
    for (char c : token) {
        if (c == '~')
            out += "~0";
        else if (c == '/')
            out += "~1";
        else
            out += c;
    }
    return out;
}

std::string unescape_pointer_token(std::string_view token) {
    std::string out;
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (token[i] != '~')
            out += token[i];
        else {
            if (++i == token.size() || (token[i] != '0' && token[i] != '1'))
                throw std::invalid_argument("bad pointer escape");
            out += token[i] == '0' ? '~' : '/';
        }
    }
    return out;
}

namespace {
using Json = detail::JsonValue;

const Json& resolve(const Json& root, std::string_view path) {
    auto node = &root;
    while (!path.empty()) {
        if (path.front() != '/') throw std::invalid_argument("pointer must start with slash");
        path.remove_prefix(1);
        auto token = unescape_pointer_token(path.substr(0, path.find('/')));
        path.remove_prefix(std::min(path.find('/'), path.size()));
        if (node->kind == Json::Kind::Array) {
            std::size_t index = 0;
            auto end = token.data() + token.size();
            auto r = std::from_chars(token.data(), end, index);
            if (r.ec != std::errc{} || r.ptr != end || (token.size() > 1 && token[0] == '0'))
                throw std::invalid_argument("bad array index");
            node = &node->arr_val.at(index);
        } else
            node = &node->obj_val.at(token);
    }
    return *node;
}

std::string html(std::string_view s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

std::string scalar(const Json& value, std::string_view json) {
    if (value.kind == Json::Kind::String) return value.str_val;
    if (value.kind == Json::Kind::Object || value.kind == Json::Kind::Array)
        throw std::invalid_argument("metric requires a scalar");
    auto tail = json.substr(value.byte_start);
    return std::string(tail.substr(0, tail.find_first_of(",]} \t\n\r")));
}

std::string number(double value, int places) {
    char buf[384];
    auto end = buf + sizeof buf;
    auto result = places < 0 ? std::to_chars(buf, end, value)
                             : std::to_chars(buf, end, value, std::chars_format::fixed, places);
    return std::string(buf, result.ptr);
}
} // namespace

RenderedMetrics render_report_metrics(std::string_view json, std::string_view sha,
                                      const std::vector<ReportMetricRecord>& records) {
    if (input_sha256(json) != sha) throw std::invalid_argument("source SHA-256 mismatch");
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    RenderedMetrics out{"<!doctype html><meta charset=\"utf-8\"><title>Route metrics</title><table>",
                        "Metric\tValue\tUnits\tSources\tExact\tDerived expression\tSHA-256\n"};
    for (const auto& r : records) {
        bool derived = r.operation != MetricOperation::Value;
        if (r.pointers.size() != (derived ? 2u : 1u) || r.decimals < -1 || r.decimals > 18)
            throw std::invalid_argument("bad metric specification");
        const auto& a = resolve(root, r.pointers[0]);
        std::string exact = scalar(a, json), display = exact, pointers = r.pointers[0], derived_expression;
        if (!derived) {
            if (a.kind == Json::Kind::Number && r.decimals >= 0) display = number(a.num_val, r.decimals);
        } else {
            const auto& b = resolve(root, r.pointers[1]);
            auto rhs = scalar(b, json);
            exact += " ; " + rhs;
            pointers += " ; " + r.pointers[1];
            auto symbol = r.operation == MetricOperation::Sum          ? " + "
                          : r.operation == MetricOperation::Difference ? " - "
                                                                       : " / ";
            derived_expression = "(" + r.pointers[0] + ")" + symbol + "(" + r.pointers[1] + ")";
            if (a.kind != Json::Kind::Number || b.kind != Json::Kind::Number) {
                display = (a.str_val == "unknown" || b.str_val == "unknown")   ? "unknown"
                          : (a.str_val == "partial" || b.str_val == "partial") ? "partial"
                                                                               : "null";
            } else {
                double x = a.num_val, y = b.num_val;
                if (r.operation == MetricOperation::Ratio && y == 0)
                    display = "unknown";
                else {
                    double z = r.operation == MetricOperation::Sum          ? x + y
                               : r.operation == MetricOperation::Difference ? x - y
                                                                            : x / y;
                    display = std::isfinite(z) ? number(z, r.decimals) : "unknown";
                }
            }
        }
        out.text += r.label + "\t" + display + "\t" + r.units + "\t" + pointers + "\t" + exact + "\t" +
                    derived_expression + "\t" + std::string(sha) + "\n";
        out.html += "<tr><th>" + html(r.label) + "</th><td><span data-json-pointer=\"" + html(r.pointers[0]) +
                    "\" data-source-sha256=\"" + std::string(sha) + "\" data-units=\"" + html(r.units) +
                    "\" data-exact=\"" + html(exact) + "\"";
        if (derived)
            out.html += " data-operand-pointer=\"" + html(r.pointers[1]) + "\" data-derived-expression=\"" +
                        html(derived_expression) + "\"";
        out.html += ">" + html(display) + "</span> " + html(r.units) + "</td></tr>";
    }
    out.html += "</table>";
    return out;
}
} // namespace kr
