// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_command_bar_actions.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <type_traits>
#include <utility>

namespace kr::ai_command_bar {
namespace {
using std::to_string;

bool selected(const Selection& s, const std::string& id, const Object& o) {
    switch (s.kind) {
    case SelectionKind::EmptyCanvas:
        return false;
    case SelectionKind::Region:
        return std::clamp(o.at.x, std::min(s.cursor.x, s.region_end.x),
                          std::max(s.cursor.x, s.region_end.x)) == o.at.x &&
               std::clamp(o.at.y, std::min(s.cursor.y, s.region_end.y),
                          std::max(s.cursor.y, s.region_end.y)) == o.at.y;
    case SelectionKind::Net:
        return s.id == o.net;
    default:
        return s.id == id;
    }
}

struct Node {
    std::string part, cap, pin, stub;
    std::size_t members = 0;
    std::string finding;
    int messages = 0;
    bool focus = false;
};

char fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

// One axial offset keeps the target exact even for diagonal moves. Choose
// the side facing the capacitor unless it would exceed the coordinate range.
Point pull(Point origin, Point cap, int distance) {
    const auto hi = INT64_MAX - distance, lo = INT64_MIN + distance;
    if (origin.x > hi || (cap.x < origin.x && origin.x >= lo))
        origin.x -= distance;
    else
        origin.x += distance;
    return origin;
}

double luminance(std::uint32_t rgb) {
    auto linear = [](unsigned channel) {
        double c = (channel & 255) / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return .2126 * linear(rgb >> 16) + .7152 * linear(rgb >> 8) + .0722 * linear(rgb);
}
} // namespace

std::string snapshot_bytes(const Board& b) {
    std::string bytes;
    auto field = [&](const std::string& s) { bytes += to_string(s.size()) + ":" + s; };
    auto number = [&](auto n) { field(to_string(n)); };
    field(b.revision);
    number(b.pull_nm);
    number(b.stub_nm);
    number(b.via_nm);
    number(b.objects.size());
    for (const auto& [id, o] : b.objects) {
        field(id);
        number(static_cast<int>(o.kind));
        field(o.net);
        number(o.at.x);
        number(o.at.y);
        number(o.width_nm);
        field(o.note);
    }
    number(b.nets.size());
    for (const auto& [name, n] : b.nets) {
        field(name);
        number(n.skew_nm);
        number(n.limit_nm);
        field(n.rule);
        number(n.return_gap);
    }
    return bytes;
}
std::string digest(const Board& b) { return input_sha256(snapshot_bytes(b)); }

int Weights::accumulate(int messages, bool hit, bool finding) const {
    return std::clamp(messages + hit * selected + finding * marker, -255, 255);
}

int Weights::residual(int messages, bool fault) const {
    return std::clamp(std::max(0, messages + fault * issue) * readout, -100, 100);
}

Catalog synthesize(const Board& b, const Selection& s, std::optional<Weights> weights) {
    const auto start = std::chrono::steady_clock::now();
    Catalog out;
    const bool pcb = s.editor == Editor::Pcb;
    std::map<std::string, Node> nodes;
    for (const auto& [id, o] : b.objects) {
        out.work += 2;
        auto& node = nodes[o.net];
        ++node.members;
        bool hit = selected(s, id, o);
        if (o.kind == Kind::Marker && (hit || node.finding.empty())) node.finding = id + " " + o.note;
        node.focus |= hit;
        auto remember = [&](std::string& target) {
            if (target.empty() || hit) target = id;
        };
        if (o.kind == Kind::Part) remember(node.part);
        if (o.kind == Kind::Decoupler) remember(node.cap);
        if (o.kind == Kind::Pin) remember(node.pin);
        if (o.kind == Kind::Stub && o.width_nm < b.stub_nm) remember(node.stub);
        if (weights)
            node.messages = weights->accumulate(node.messages, hit, o.kind == Kind::Marker);
    }
    for (const auto& [name, net] : b.nets) {
        ++out.work;
        auto& node = nodes[name];
        node.focus |= s.kind == SelectionKind::Net && s.id == name;
        const int context = node.focus ? 1000 : 0;
        auto add = [&](std::string verb, std::string label, int rank, bool issue = false,
                       std::optional<Delta> edit = {}) {
            ++out.work;
            const int residual = weights ? weights->residual(node.messages, issue) : 0;
            out.ranked.push_back(
                {verb + "/" + name, name + "  " + label, context + rank + residual, std::move(edit)});
        };
        add("rule", "Explain .kicad_dru: " + (net.rule.empty() ? "no matching rule" : net.rule), 30);
        add("inspect", "Inspect connectivity (" + to_string(node.members) + " objects)", 10);
        if (!node.finding.empty()) add("marker", "Explain " + node.finding, 95, true);
        if (!pcb) {
            add("erc",
                "Triage ERC: " + (node.finding.empty() ? "check " + to_string(node.members) + " connections"
                                                       : node.finding),
                60, !node.finding.empty());
            if (!node.pin.empty()) {
                const auto& pin = b.objects.at(node.pin);
                auto after = pin;
                const auto review = "Review ERC: " + node.pin + " on " + name;
                if (after.note.find(review) == std::string::npos) {
                    if (!after.note.empty()) after.note += "\n";
                    after.note += review;
                }
                add("pin-check", "Flag pin " + node.pin + " for ERC review", 90, true,
                    Delta{node.pin, pin, after});
            }
            continue;
        }
        const bool miss = net.skew_nm > net.limit_nm;
        add("skew",
            "Length match: skew " + to_string(net.skew_nm) + " nm " + (miss ? "exceeds " : "within ") +
                to_string(net.limit_nm) + " nm",
            miss ? 75 : 20, miss);
        if (!node.stub.empty() && b.stub_nm > 0) {
            const auto& stub = b.objects.at(node.stub);
            auto after = stub;
            after.width_nm = b.stub_nm;
            add("widen", "Widen stub " + node.stub + " to " + to_string(b.stub_nm) + " nm", 80, true,
                Delta{node.stub, stub, after});
        }
        if (!node.part.empty() && !node.cap.empty() && b.pull_nm > 0) {
            const auto& cap = b.objects.at(node.cap);
            auto origin = b.objects.at(node.part).at;
            if (exact::contact(origin, origin, cap.at, b.pull_nm) == exact::Contact::Apart) {
                auto after = cap;
                after.at = pull(origin, cap.at, b.pull_nm);
                auto mm = to_string(1000000 + b.pull_nm % 1000000);
                mm = to_string(b.pull_nm / 1000000) + "." + mm.substr(1);
                add("pull", "Pull " + node.cap + " within " + mm + " mm of " + node.part, 90, true,
                    Delta{node.cap, cap, after});
            }
        }
        if (b.via_nm > 0 && b.nets.contains("GND") && (net.return_gap || name == "GND")) {
            auto via = [&](const std::string& verb, std::string label, int score) {
                std::string id =
                    verb + "/" + name + "/" + to_string(s.cursor.x) + "/" + to_string(s.cursor.y);
                if (!b.objects.contains(id))
                    add(verb, std::move(label), score, true,
                        Delta{id, {}, Object{Kind::Via, "GND", s.cursor, b.via_nm}});
            };
            if (net.return_gap) via("return", "Repair return path with GND via at cursor", 85);
            if (name == "GND") via("stitch", "Place GND stitching via at cursor", 70);
        }
    }
    std::sort(out.ranked.begin(), out.ranked.end(), [](const Action& a, const Action& b) {
        return a.score == b.score ? a.id < b.id : a.score > b.score;
    });
    out.latency_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
            .count();
    return out;
}

std::vector<Action> Catalog::top_three() const {
    return {ranked.begin(), ranked.begin() + std::min<std::size_t>(3, ranked.size())};
}
std::vector<Action> Catalog::search(std::string_view query) const {
    std::vector<Action> matches;
    for (const auto& a : ranked) {
        std::size_t pos = 0;
        for (char c : a.id + " " + a.label)
            if (pos < query.size() && fold(c) == fold(query[pos])) ++pos;
        if (pos == query.size()) matches.push_back(a);
    }
    return matches;
}

CommandBar::CommandBar(Board& live, Selection selection, Verify verify, std::optional<Weights> weights)
    : live_(live), selection_(std::move(selection)), verify_(std::move(verify)), weights_(weights) {}

GhostPreview CommandBar::evaluate(Board& copy) const {
    GhostPreview p;
    p.action = items_[index_];
    p.before_sha256 = digest(copy);
    if (p.action.edit) {
        const auto& edit = *p.action.edit;
        copy.objects.insert_or_assign(edit.id, edit.after);
    }
    p.after_sha256 = digest(copy);
    if (!verify_) return p;
    const Board before = live_;
    Report a, b;
    try {
        a = verify_(before);
        b = verify_(copy);
    } catch (...) {
        return p; // Unavailable solver. Keep the diff visible but unverified.
    }
    auto valid = [](const Report& r, const std::string& hash) {
        return r.complete && r.board_sha256 == hash && !r.violations.contains("") && r.hpwl_nm >= 0 &&
               r.thermal_mk >= 0 && r.current_ma >= 0;
    };
    if (!valid(a, p.before_sha256) || !valid(b, p.after_sha256)) return p;
    p.drc_before = a.violations.size();
    p.drc_after = b.violations.size();
    for (const auto& id : b.violations)
        if (!a.violations.contains(id)) ++p.new_violations;
    p.hpwl_delta_nm = b.hpwl_nm - a.hpwl_nm;
    p.thermal_delta_mk = b.thermal_mk - a.thermal_mk;
    p.current_delta_ma = b.current_ma - a.current_ma;
    p.verified = p.new_violations == 0;
    return p;
}

bool CommandBar::key(Key k, std::string text) {
    if (k == Key::Undo) return undo_last();
    if (k == Key::Open) {
        catalog_ = synthesize(live_, selection_, weights_);
        base_ = digest(live_);
        items_ = catalog_.ranked;
        index_ = 0;
        ghost_.reset();
        open_ = true;
        return true;
    }
    if (!open_) return false;
    if (k == Key::EnterApply) {
        if (!ghost_ || !ghost_->verified || ghost_->new_violations ||
            ghost_->before_sha256 == ghost_->after_sha256 || base_ != digest(live_))
            return false;
        Board copy = live_;
        if (evaluate(copy) != *ghost_ || base_ != digest(live_)) return false;
        Transaction tx{ghost_->action.id, base_, ghost_->after_sha256};
        // The checks and all possibly throwing allocations precede publication.
        static_assert(std::is_nothrow_move_assignable_v<Board> &&
                      std::is_nothrow_move_assignable_v<std::optional<Transaction>>);
        if (!undo_) undo_.emplace();
        *undo_ = std::move(live_);
        live_ = std::move(copy);
        last_ = std::move(tx);
        k = Key::EscapeCancel;
    }
    ghost_.reset();
    if (k == Key::EscapeCancel) {
        open_ = false;
        return true;
    }
    if (k == Key::Filter) {
        items_ = catalog_.search(text);
        index_ = 0;
        return true;
    }
    if (items_.empty()) return false;
    if (k == Key::HoverPreview) {
        if (!text.empty()) {
            auto it =
                std::find_if(items_.begin(), items_.end(), [&](const Action& a) { return a.id == text; });
            if (it == items_.end()) return false;
            index_ = static_cast<std::size_t>(it - items_.begin());
        }
        Board copy = live_;
        if (digest(copy) != base_) return false;
        ghost_ = evaluate(copy);
    } else {
        index_ = (index_ + (k == Key::ArrowUp ? items_.size() - 1 : 1)) % items_.size();
    }
    return true;
}

bool CommandBar::undo_last() {
    if (!undo_ || digest(live_) != last_->after_sha256) return false;
    live_ = std::move(*undo_);
    undo_.reset();
    open_ = false;
    ghost_.reset();
    return true;
}

std::optional<std::array<Rect, 3>> radial(int x, int y, int width, int height, int dpi) {
    if (dpi != 100 && dpi != 200) return {};
    const int scale = dpi / 100, w = 144 * scale, h = 36 * scale, gap = 8 * scale;
    const int dx = w + gap, dy = h + gap;
    if (width < 2 * dx || height < 2 * dy) return {};
    x = std::clamp(x, dx, width - dx);
    y = std::clamp(y, dy, height - dy);
    return std::array<Rect, 3>{
        {{x - w / 2, y - dy, w, h}, {x - dx, y + gap, w, h}, {x + gap, y + gap, w, h}}};
}
bool Theme::accessible() const {
    auto contrast = [&](unsigned c) {
        double a = luminance(c), b = luminance(fill);
        return (std::max(a, b) + .05) / (std::min(a, b) + .05);
    };
    return contrast(text) >= 4.5 && contrast(focus) >= 3;
}
} // namespace kr::ai_command_bar
