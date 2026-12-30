// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cad_console_strokes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace kr::cad {
namespace {
using View = std::string_view;
constexpr std::int64_t limit = 1'000'000'000'000'000;

bool valid(ConsolePoint p) {
    return p.x_nm >= -limit && p.x_nm <= limit && p.y_nm >= -limit && p.y_nm <= limit;
}

std::optional<std::int64_t> decimal(View s, std::int64_t scale) {
    const bool negative = s.starts_with('-');
    if (negative || s.starts_with('+')) s.remove_prefix(1);
    std::int64_t whole = 0, part = 0, divisor = 1;
    bool dot = false, digit = false;
    for (char c : s) {
        if (!dot && c == '.') {
            dot = true;
            continue;
        }
        if (c < '0' || c > '9') return {};
        digit = true;
        if (dot) {
            if (divisor == 1'000'000'000) return {};
            divisor *= 10;
            part = part * 10 + (c - '0');
        } else {
            whole = whole * 10 + (c - '0');
            if (whole > limit / scale) return {};
        }
    }
    if (!digit || (dot && divisor == 1)) return {};
    const auto value = whole * scale + (part * scale + divisor / 2) / divisor;
    if (value > limit) return {};
    return negative ? -value : value;
}

View word(View& s) {
    constexpr View spaces = " \t\r\n";
    s.remove_prefix(std::min(s.size(), s.find_first_not_of(spaces)));
    auto token = s.substr(0, s.find_first_of(spaces));
    s.remove_prefix(token.size());
    return token;
}

constexpr std::array<View, 6> motions{"x", "y", "ix", "iy", "iangle", "pick"};
constexpr std::array<std::pair<View, Action>, 6> actions{{{"ZoomFit", Action::ZoomFit},
                                                          {"ZoomIn", Action::ZoomIn},
                                                          {"FlipLayer", Action::FlipLayer},
                                                          {"AddVia", Action::AddVia},
                                                          {"Cancel", Action::Cancel},
                                                          {"Undo", Action::Undo}}};

bool motion(View name) {
    return std::find(motions.begin(), motions.end(), name) != motions.end();
}

std::optional<Action> action(View name) {
    for (auto [label, cmd] : actions)
        if (label == name) return cmd;
    return {};
}

std::optional<Event> move(View name, View args, ConsolePoint p) {
    const auto first = word(args);
    const auto second = word(args);
    if (!word(args).empty()) return {};
    const bool polar = name == "iangle";
    const auto a = polar ? decimal(first, 1'000'000) : distance_nm(first);
    const auto b = distance_nm(second);
    if (!a || (!second.empty() && !b)) return {};
    if (polar) {
        if (!b) return {};
        const double angle = (*a % 360'000'000) * (std::numbers::pi / 180'000'000);
        p.x_nm += std::llround(*b * std::cos(angle));
        p.y_nm += std::llround(*b * std::sin(angle));
    } else if (name == "y" || name == "iy") {
        if (b) return {};
        p.y_nm = name == "iy" ? p.y_nm + *a : *a;
    } else if (name == "ix") {
        p.x_nm += *a;
        p.y_nm += b.value_or(0);
    } else {
        if (name == "pick" && !b) return {};
        p = {*a, b.value_or(p.y_nm)};
    }
    if (!valid(p)) return {};
    return Event{name == "pick" ? Action::Pick : Action::Move, p};
}

Result fail(std::string error) {
    return {{}, std::move(error)};
}

struct Direction {
    int cell;
    double radians;
};
using Signature = std::array<Direction, 32>;

double distance(Pixel a, Pixel b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

std::optional<Signature> signature(std::span<const Pixel> path, double minimum) {
    if (path.size() < 2) return {};
    std::vector<double> length(path.size());
    double extent = 0;
    for (std::size_t i = 1; i < path.size(); ++i) {
        length[i] = length[i - 1] + distance(path[i - 1], path[i]);
        extent = std::max(extent, distance(path.front(), path[i]));
    }
    if (!std::isfinite(length.back()) || length.back() <= 0 || extent < minimum) return {};
    Signature result{};
    Pixel last = path.front();
    std::size_t j = 1;
    constexpr double octant = std::numbers::pi / 4;
    // Row-major cells in a 3x3 grid, center reserved for no movement.
    constexpr int cells[] = {5, 8, 7, 6, 3, 0, 1, 2};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto d = length.back() * ((i + 1.0) / result.size());
        while (length[j] < d)
            ++j;
        if (length[j] == length[j - 1]) return {};
        const double f = (d - length[j - 1]) / (length[j] - length[j - 1]);
        Pixel p{std::lerp(path[j - 1].x, path[j].x, f), std::lerp(path[j - 1].y, path[j].y, f)};
        if (distance(p, last) == 0) return {};
        const double angle = std::atan2(p.y - last.y, p.x - last.x);
        result[i] = {cells[(std::lround(angle / octant) + 8) % 8], angle};
        last = p;
    }
    return result;
}
} // namespace

std::optional<std::int64_t> distance_nm(View s) {
    std::int64_t scale = 1'000'000;
    if (s.ends_with("mil")) {
        s.remove_suffix(3);
        scale = 25'400;
    } else if (s.ends_with("um")) {
        s.remove_suffix(2);
        scale = 1000;
    } else if (s.ends_with("mm"))
        s.remove_suffix(2);
    return decimal(s, scale);
}

Console::Console(ConsolePoint origin) : cursor_(origin) {
    if (!valid(cursor_)) throw std::invalid_argument("cursor outside coordinate range");
}

Result Console::execute(View line) {
    auto tail = line;
    const auto op = word(tail);
    if (op != "funckey" && op != "alias") return run(line);
    auto name = word(tail);
    if (name.empty() || tail.find_first_not_of(" \t\r\n") == View::npos) return fail("invalid binding");
    // Forward references are allowed, malformed coordinates never become bindings.
    for (View body = tail;;) {
        const auto end = body.find(';');
        auto args = body.substr(0, end);
        auto command = word(args);
        if (motion(command)) {
            if (!move(command, args, {})) return fail("invalid macro coordinates");
        } else if (command.empty() || !word(args).empty())
            return fail("invalid macro command");
        if (end == View::npos) break;
        body.remove_prefix(end + 1);
    }
    if (op == "funckey") {
        if (name.size() != 1 || name.front() < '!' || name.front() > '~') return fail("expected single key");
        if (!keys_.emplace(name.front(), tail).second) return fail("key conflict: " + std::string(name));
    } else {
        if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") !=
            View::npos)
            return fail("invalid alias name");
        if (motion(name) || action(name) || name == "funckey" || name == "alias" ||
            !aliases_.emplace(name, tail).second)
            return fail("alias conflict: " + std::string(name));
    }
    return {};
}

Result Console::key(char key) {
    auto it = keys_.find(key);
    return it == keys_.end() ? fail("unbound key") : run(it->second);
}

Result Console::run(View program) {
    Result result;
    std::vector<View> active;
    ConsolePoint p = cursor_;
    std::size_t budget = 4096;
    auto expand = [&](auto& self, View remaining) -> std::string {
        while (true) {
            if (budget-- == 0 || active.size() > 32) return "macro limit exceeded";
            auto end = remaining.find(';');
            auto args = remaining.substr(0, end);
            auto name = word(args);
            if (motion(name)) {
                auto ev = move(name, args, p);
                if (!ev) return "invalid coordinates: " + std::string(name);
                result.events.push_back(*ev);
                p = ev->position;
            } else if (name.empty() || !word(args).empty()) {
                return "expected a single command name";
            } else if (auto cmd = action(name)) {
                result.events.push_back({*cmd, p});
            } else {
                auto it = aliases_.find(name);
                if (it == aliases_.end()) return "unknown command: " + std::string(name);
                if (std::find(active.begin(), active.end(), name) != active.end())
                    return "alias cycle: " + std::string(name);
                active.push_back(name);
                auto error = self(self, it->second);
                active.pop_back();
                if (!error.empty()) return error;
            }
            if (end == View::npos) return {};
            remaining.remove_prefix(end + 1);
        }
    };
    auto error = expand(expand, program);
    if (!error.empty()) return fail(error);
    if (recording_) tape_.insert(tape_.end(), result.events.begin(), result.events.end());
    cursor_ = p;
    return result;
}

void Console::start_recording() {
    tape_.clear();
    recording_ = true;
}
std::vector<Event> Console::stop_recording() {
    recording_ = false;
    return std::exchange(tape_, {});
}

Result Console::replay(std::span<const Event> sequence) {
    for (const auto& e : sequence)
        if (!valid(e.position) || e.action < Action::Move || e.action > Action::Undo) return fail("invalid event");
    Result result{{sequence.begin(), sequence.end()}, {}};
    if (!sequence.empty()) cursor_ = sequence.back().position;
    return result;
}

std::optional<Action> recognize(std::span<const Sample> input, Capture capture, std::span<const Stroke> templates,
                                Guards guards) {
    if (capture != Capture::GestureButton || input.size() < 2 ||
        !(guards.travel_px > 0 && guards.speed_px_per_s > 0 && guards.max_angle_deg > 0 &&
          guards.max_angle_deg <= 45))
        return {};
    std::vector<Pixel> path;
    double travel = 0;
    for (const auto& sample : input) {
        if (!path.empty()) {
            if (sample.time_ms < input[path.size() - 1].time_ms) return {};
            travel += distance(path.back(), sample.point);
        }
        path.push_back(sample.point);
    }
    const auto elapsed = input.back().time_ms - input.front().time_ms;
    if (!elapsed || travel * 1000 < guards.speed_px_per_s * elapsed) return {};
    const auto observed = signature(path, guards.travel_px);
    if (!observed) return {};
    double best = guards.max_angle_deg;
    std::optional<Action> winner;
    for (const auto& pattern : templates) {
        auto reference = signature(pattern.path, 0);
        if (!reference) continue;
        double error = 0;
        for (std::size_t i = 0; i < reference->size(); ++i) {
            auto a = (*reference)[i], b = (*observed)[i];
            const auto angle = std::remainder(a.radians - b.radians, 2 * std::numbers::pi);
            error += std::abs(angle) * 180 / std::numbers::pi + (a.cell == b.cell ? 0 : 5);
        }
        error /= reference->size();
        if (error < best) {
            best = error;
            winner = pattern.action;
        } else if (error == best && winner != pattern.action)
            winner.reset();
    }
    return winner;
}
} // namespace kr::cad
