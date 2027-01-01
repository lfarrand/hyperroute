// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_hazard_explorer.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace kr::hazard {
namespace {
using S = std::string;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid hazard, evidence or review");
}

S quote(const S& text) {
    constexpr char hex[] = "0123456789abcdef";
    S out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

S number(double x) {
    require(std::isfinite(x));
    char buf[64];
    const auto end = std::to_chars(buf, buf + sizeof buf, x == 0 ? 0. : x);
    return {buf, end.ptr};
}
S point(Vec2 p) { return "[" + number(p.x) + "," + number(p.y) + "]"; }
S box(Box b) {
    require(!b.empty());
    return "[" + number(b.x0) + "," + number(b.y0) + "," + number(b.x1) + "," + number(b.y1) + "]";
}
bool intersects(Box a, Box b) {
    return a.x0 <= b.x1 && a.y0 <= b.y1 && b.x0 <= a.x1 && b.y0 <= a.y1;
}

S geometry(const Shape& s) {
    S out = "[" + std::to_string(static_cast<int>(s.kind));
    if (s.kind == Shape::Kind::Polygon) {
        require(s.pts.size() >= 3);
        for (auto p : s.pts) out += "," + point(p);
    } else {
        require(s.r > 0);
        out += "," + point(s.a) + "," + number(s.r);
        if (s.kind == Shape::Kind::Capsule) out += "," + point(s.b);
    }
    out += ",[";
    for (const auto& h : s.holes) {
        if (&h != &s.holes.front()) out += ",";
        out += geometry(h);
    }
    return out + "]]";
}

} // namespace

S label(Domain d) {
    return std::array{"DRC", "LiveDFx", "IPC4761", "DFSC", "Electrical", "Clearance3D", "SI", "PI",
                      "EMC", "Insulation", "DFM", "DFA", "DFT"}
        .at(static_cast<std::size_t>(d));
}
S label(Severity s) {
    return std::array{"Info", "Warning", "Error", "Critical"}.at(static_cast<std::size_t>(s));
}
S label(Status s) {
    return std::array{"Open", "Waived", "Invalidated"}.at(static_cast<std::size_t>(s));
}
S label(Change c) {
    return std::array{"New", "Fixed", "Persisting", "WaiverInvalidated"}.at(static_cast<std::size_t>(c));
}

namespace {
struct Evidence {
    Box bounds;
    S digest;
};

// Hash each board object once. Include the object ID and kind, so a replacement,
// deletion, layer transfer or move into/out of the witness changes the digest.
std::vector<Evidence> evidence(const Revision& r) {
    std::vector<Evidence> objects;
    auto add = [&](const S& kind, const S& id, Box bounds, const S& data) {
        require(!id.empty());
        objects.push_back({bounds, input_sha256("[" + quote(kind) + "," + quote(id) + "," +
                                               box(bounds) + "," + data + "]")});
    };
    for (const auto& [id, c] : r.copper)
        add("copper", id, c.shape.bbox(), quote(c.net) + "," + quote(c.layer) + "," + geometry(c.shape));
    for (const auto& [id, p] : r.placements)
        add("placement", id, p.bounds, quote(p.ref) + "," + quote(p.footprint) + "," + quote(p.side) +
            "," + number(p.angle_deg) + "," + number(p.height_um));
    for (const auto& [id, rule] : r.rules) {
        require(!rule.definition.empty());
        if (rule.region) add("rule", id, *rule.region, quote(rule.definition));
    }
    return objects;
}

S fingerprint(const Finding& f, const Revision& r, const std::vector<Evidence>& objects) {
    require(!f.id.empty() && !f.rule.empty() && r.rules.contains(f.rule) && !f.unit.empty() &&
            f.footprint.contains(f.from) && f.footprint.contains(f.to));
    const auto& rule = r.rules.at(f.rule);
    require(!rule.region || intersects(*rule.region, f.footprint));
    S input = "[" + quote(f.id) + "," + quote(label(f.domain)) + "," + quote(label(f.severity)) +
              "," + quote(f.net) + "," + quote(f.component) + "," + quote(f.layer) + "," +
              quote(f.rule) + "," + quote(rule.definition) + "," + box(f.footprint) + "," +
              point(f.from) + "," + point(f.to) + "," + number(f.measured) + "," +
              number(f.required) + "," + quote(f.unit) + "," + quote(f.detail) + "," +
              std::to_string(f.located) + "," + std::to_string(f.has_measurement) + "," +
              std::to_string(f.has_limit) + "," + quote(r.common_evidence) + "]";
    for (const auto& item : objects)
        if (!f.located || intersects(item.bounds, f.footprint)) input += item.digest;
    return input_sha256(input);
}

template<class T>
bool match(const std::set<T>& allowed, const T& value) {
    return allowed.empty() || allowed.contains(value);
}
} // namespace

Diagram Row::diagram(double margin_um) const {
    require(std::isfinite(margin_um) && margin_um >= 0);
    return {finding.footprint.inflated(margin_um), finding.from, finding.to,
            (finding.has_measurement ? number(finding.measured) + " " + finding.unit + " measured" : "No measurement") +
            (finding.has_limit ? ", " + number(finding.required) + " " + finding.unit + " required" : "")};
}

Diff Explorer::refresh(const Revision& revision) {
    require(!revision.name.empty());
    const auto objects = evidence(revision);
    std::map<S, Row> next;
    Diff changes;
    for (const auto& f : revision.findings) {
        auto [it, fresh] = next.emplace(f.id, Row{f, fingerprint(f, revision, objects), {}});
        require(fresh);
        auto& row = it->second;
        auto prev = rows_.find(f.id);
        if (prev == rows_.end()) {
            changes[f.id] = Change::New;
            continue;
        }
        require(prev->second.finding.domain == f.domain);
        row.review = prev->second.review;
        changes[f.id] = Change::Persisting;
        if (row.review.status == Status::Waived &&
            (revision.continuity_lost || row.review.waiver->fingerprint != row.fingerprint)) {
            row.review.status = Status::Invalidated;
            changes[f.id] = Change::WaiverInvalidated;
        }
    }
    for (const auto& [id, _] : rows_)
        if (!next.contains(id)) changes[id] = Change::Fixed;

    S event = "{\"action\":\"refresh\",\"changes\":[";
    for (const auto& [id, change] : changes) {
        if (event.back() != '[') event += ",";
        const auto& row = change == Change::Fixed ? rows_.at(id) : next.at(id);
        event += "{\"change\":" + quote(label(change)) + ",\"fingerprint\":" + quote(row.fingerprint) +
                 ",\"id\":" + quote(id) + ",\"status\":" + quote(label(row.review.status)) + "}";
    }
    events_.push_back(event + "],\"revision\":" + quote(revision.name) + "}");
    revision_ = revision.name;
    rows_ = std::move(next);
    history_.clear();
    cursor_ = 0;
    return changes;
}

Groups Explorer::group(const std::vector<Dimension>& by, const Filter& filter) const {
    Groups result;
    for (const auto& [id, row] : rows_) {
        const auto& f = row.finding;
        if (!match(filter.domains, f.domain) || !match(filter.severities, f.severity) ||
            !match(filter.nets, f.net) || !match(filter.components, f.component) ||
            !match(filter.layers, f.layer) || !match(filter.statuses, row.review.status)) continue;
        std::vector<S> key;
        for (auto dim : by) {
            switch (dim) {
                case Dimension::Domain: key.push_back(label(f.domain)); break;
                case Dimension::Severity: key.push_back(label(f.severity)); break;
                case Dimension::Net: key.push_back(f.net); break;
                case Dimension::Component: key.push_back(f.component); break;
                case Dimension::Layer: key.push_back(f.layer); break;
                case Dimension::Status: key.push_back(label(row.review.status)); break;
            }
        }
        result[key].push_back(id);
    }
    return result;
}

void Explorer::apply(Edit edit, S event) {
    for (const auto& [id, review] : edit.after) {
        auto& current = rows_.at(id).review;
        edit.before.emplace(id, current);
        current = review;
    }
    edit.event = events_.size();
    events_.push_back(std::move(event));
    history_.resize(cursor_);
    history_.push_back(std::move(edit));
    ++cursor_;
}

void Explorer::comment(const S& id, Comment entry) {
    require(!entry.id.empty() && !entry.reviewer.empty() && !entry.text.empty());
    auto review = at(id).review;
    bool parent = entry.parent.empty();
    for (const auto& c : review.comments) {
        require(c.id != entry.id);
        if (c.id == entry.parent) parent = true;
    }
    require(parent);
    entry.revision = revision_;
    review.comments.push_back(entry);
    Edit edit;
    edit.after.emplace(id, std::move(review));
    apply(std::move(edit), "{\"action\":\"comment\",\"comment\":" + quote(entry.id) + ",\"id\":" + quote(id) +
          ",\"parent\":" + quote(entry.parent) + ",\"reviewer\":" + quote(entry.reviewer) +
          ",\"revision\":" + quote(revision_) + ",\"text\":" + quote(entry.text) +
          ",\"timestamp\":" + quote(entry.timestamp) + "}");
}

void Explorer::flag(const S& id, bool flagged) {
    Edit edit;
    auto& review = edit.after[id] = at(id).review;
    review.flagged = flagged;
    apply(std::move(edit), S("{\"action\":\"flag\",\"flagged\":") + (flagged ? "true" : "false") +
          ",\"id\":" + quote(id) + ",\"revision\":" + quote(revision_) + "}");
}

void Explorer::waive(const std::set<S>& ids, S reviewer, S reason, S timestamp) {
    require(!ids.empty() && !reviewer.empty() && !reason.empty());
    Edit edit;
    S event = "{\"action\":\"waive\",\"items\":[";
    for (const auto& id : ids) {
        const auto& row = at(id);
        Review review = row.review;
        review.waiver = Waiver{reviewer, reason, row.fingerprint, revision_, timestamp};
        review.status = Status::Waived;
        edit.after.emplace(id, std::move(review));
        if (event.back() != '[') event += ",";
        event += "{\"fingerprint\":" + quote(row.fingerprint) + ",\"id\":" + quote(id) + "}";
    }
    apply(std::move(edit), event + "],\"reason\":" + quote(reason) + ",\"reviewer\":" + quote(reviewer) +
          ",\"revision\":" + quote(revision_) + ",\"timestamp\":" + quote(timestamp) + "}");
}

bool Explorer::undo() {
    if (!cursor_) return false;
    const auto& edit = history_[--cursor_];
    for (const auto& [id, review] : edit.before) rows_.at(id).review = review;
    events_.push_back("{\"action\":\"undo\",\"event\":" + std::to_string(edit.event) + "}");
    return true;
}
bool Explorer::redo() {
    if (cursor_ == history_.size()) return false;
    const auto& edit = history_[cursor_++];
    for (const auto& [id, review] : edit.after) rows_.at(id).review = review;
    events_.push_back("{\"action\":\"redo\",\"event\":" + std::to_string(edit.event) + "}");
    return true;
}

S Explorer::audit_json() const {
    S out = "{\"events\":[";
    for (const auto& event : events_) {
        if (out.back() != '[') out += ",";
        out += event;
    }
    return out + "]}";
}
} // namespace kr::hazard
