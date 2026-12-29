// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/idx_exchange.hpp"
#include "kr/board_input.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace kr {
namespace {

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

int scaled(double value, double scale = 1000000) {
    const double n = value * scale;
    require(std::isfinite(n) && std::abs(n) <= std::numeric_limits<int>::max() &&
            std::abs(n - std::round(n)) < 0.00001, "IDX cannot represent this dimension.");
    return static_cast<int>(std::round(n));
}

std::string mm(int nm) {
    const auto magnitude = std::abs(static_cast<long long>(nm));
    auto text = std::to_string(magnitude / 1000000);
    if (magnitude % 1000000) {
        text += "." + std::to_string(1000000 + magnitude % 1000000).substr(1);
        while (text.back() == '0') text.pop_back();
    }
    return nm < 0 ? "-" + text : text;
}

Vec2 um(IdxPoint p) { return {p.x / 1000.0, p.y / 1000.0}; }

std::string field(const KiCadSExpr& node, std::string_view key) {
    const auto* child = node.find(key);
    return child ? child->atom_at(1) : "";
}

bool locked(const KiCadSExpr& node) {
    for (const auto& child : node.items) {
        if (!child.is_list && !child.quoted && child.atom == "locked") return true;
        if (child.head() == "locked" && (child.size() != 2 || child.atom_at(1) != "no")) return true;
    }
    return false;
}

const KiCadSExpr* height_field(const KiCadSExpr& node) {
    const KiCadSExpr* height = nullptr;
    for (const auto* p : node.find_all("property")) {
        if (p->atom_at(1) != "Height") continue;
        require(!height, "Duplicate component height.");
        height = p;
    }
    return height;
}

std::vector<const KiCadSExpr*> vertices(const KiCadSExpr& node) {
    if (node.head() == "gr_circle") return {node.find("center"), node.find("end")};
    if (node.head() == "gr_arc") return {node.find("start"), node.find("mid"), node.find("end")};
    if (node.head() == "gr_poly" || node.head() == "zone") {
        const auto* polygon = &node;
        if (node.head() == "zone") {
            require(node.find_all("polygon").size() == 1, "IDX needs one keepout polygon.");
            polygon = node.find("polygon");
        }
        const auto* pts = polygon->find("pts");
        require(pts && pts->size() == pts->find_all("xy").size() + 1, "IDX needs straight polygon edges.");
        return pts->find_all("xy");
    }
    return {node.find("start"), node.find("end")};
}

bool region(IdxKind kind) {
    return kind == IdxKind::Keepin || kind == IdxKind::Bend || kind == IdxKind::HeightKeepout;
}

std::string context(const IdxRevision& r) {
    auto text = input_sha256(r.files.project) + input_sha256(r.files.rules);
    if (r.enclosure) {
        const auto& e = *r.enclosure;
        require(e.low.x < e.high.x && e.low.y < e.high.y && e.front_height > 0 && e.back_height > 0,
                "Invalid enclosure limits.");
        for (int n : {e.low.x, e.low.y, e.high.x, e.high.y, e.front_height, e.back_height})
            text += "," + std::to_string(n);
    }
    return input_sha256(text);
}

IdxItems objects(const IdxRevision& r, const KiCadPcb& pcb, const PlacementBoard& placement) {
    auto items = r.regions;
    for (const auto& entry : items)
        require(region(entry.second.kind) && entry.second.source.empty(), "Invalid local IDX region.");
    const auto groups = placement.locked_group_members();
    std::set<std::string> ids;
    for (const auto& node : pcb.root.items) {
        if (!node.is_list) continue;
        const auto id = field(node, "uuid");
        require(node.find_all("uuid").size() <= 1 && (id.empty() || ids.insert(id).second),
                "Duplicate board identifier.");
        const auto& key = node.head();
        const bool edge = key.starts_with("gr_") && field(node, "layer") == "Edge.Cuts";
        const bool keepout = key == "zone" && node.find("keepout");
        if (key != "footprint" && !edge && !keepout) continue;
        require(!id.empty(), "Each IDX object needs a board UUID.");
        IdxItem item;
        item.locked = locked(node) || groups.contains(id);
        item.source = input_sha256(std::string_view(pcb.raw_text).substr(node.byte_start, node.byte_end - node.byte_start));
        if (key == "footprint") {
            const auto* part = placement.find_part_by_uuid(id);
            require(part && node.find_all("at").size() == 1, "Invalid IDX footprint.");
            item.points.push_back({scaled(part->x_um, 1000), scaled(part->y_um, 1000)});
            item.angle = scaled(part->angle_deg, 1000);
            item.back = part->side == PlacementSide::Back;
            item.locked |= part->locked;
            for (const auto* pad : node.find_all("pad")) item.locked |= locked(*pad);
            if (part->pads.size() == 1 && is_mounting_hole_placement_pad(*part, part->pads.front())) {
                const auto& pad = part->pads.front();
                require(pad.local_position_um.x == 0 && pad.local_position_um.y == 0,
                        "IDX needs a centred mounting hole.");
                item.kind = IdxKind::MountingHole;
                item.drill = scaled(pad.drill_um, 1000);
            } else if (const auto* height = height_field(node)) {
                item.height = scaled(height->number_at(2));
                require(item.height > 0, "Invalid component height.");
            }
        } else {
            if (key == "gr_rect") item.shape = IdxShape::Rect;
            else if (key == "gr_circle") item.shape = IdxShape::Circle;
            else if (key == "gr_line") item.shape = IdxShape::Line;
            else if (key == "gr_arc") item.shape = IdxShape::Arc;
            else if (key == "gr_poly" || keepout) item.shape = IdxShape::Polygon;
            else throw std::invalid_argument("Unsupported IDX board edge.");
            for (const auto* pt : vertices(node)) {
                require(pt && pt->size() == 3, "Incomplete IDX geometry.");
                item.points.push_back({scaled(pt->number_at(1)), scaled(pt->number_at(2))});
            }
            require(item.points.size() >= 2, "Incomplete IDX shape.");
            item.kind = keepout ? IdxKind::Keepout : IdxKind::Outline;
            if (edge) {
                const auto rim = um(item.points[item.shape == IdxShape::Circle ? 1 : 0]);
                for (const auto& cut : placement.cutouts)
                    if (dist_point_shape(rim, cut) <= kZeroGap) item.kind = IdxKind::Cutout;
            }
        }
        require(items.emplace(id, std::move(item)).second, "Duplicate IDX identifier.");
    }
    return items;
}

void compatible(const IdxItem& base, const IdxItem& next) {
    require(base.kind == next.kind && base.shape == next.shape && base.points.size() == next.points.size() &&
            base.locked == next.locked && base.drill == next.drill && base.back == next.back &&
            base.source == next.source && (base.height == 0) == (next.height == 0),
            "An IDX change cannot replace the object, its lock or its electrical data.");
    if (next.shape == IdxShape::Arc) {
        const auto first = um(next.points.at(0));
        require(cross(um(next.points.at(1)) - first, um(next.points.at(2)) - first) != 0,
                "The IDX arc has no curvature.");
    }
    if (next.shape != IdxShape::Polygon) return;
    const auto& points = next.points;
    const auto count = points.size() - (points.front() == points.back() ? 1u : 0u);
    require(count >= 3, "The IDX polygon has too few vertices.");
    auto vertex = [&](std::size_t n) { return um(points[n % count]); };
    for (std::size_t i = 0; i < count; ++i) {
        const auto a = vertex(i), b = vertex(i + 1), c = vertex(i + 2);
        require(a.x != b.x || a.y != b.y, "The IDX polygon has a zero length edge.");
        require(cross(b - a, c - b) != 0 || dot(b - a, c - b) > 0, "The IDX polygon folds back.");
        for (std::size_t j = i + 2; j < count; ++j) {
            if (i == 0 && j + 1 == count) continue;
            if (segments_intersect(a, b, vertex(j), vertex(j + 1)))
                throw std::invalid_argument("The IDX polygon crosses itself.");
        }
    }
}

IdxRevision edit(const IdxRevision& current, const IdxItems& selected) {
    IdxRevision copy = current;
    const auto pcb = read_kicad_pcb(copy.files.board);
    KiCadEditSet edits;
    std::vector<PlacementMove> moves;
    for (const auto& [id, item] : selected)
        if (region(item.kind)) copy.regions.at(id) = item;
    for (std::size_t n = 0; n < pcb.root.size(); ++n) {
        const auto& node = pcb.root.items[n];
        if (!node.is_list) continue;
        const auto id = field(node, "uuid");
        if (!selected.contains(id)) continue;
        const auto& item = selected.at(id);
        if (region(item.kind)) continue;
        auto raw = pcb.raw_text.substr(node.byte_start, node.byte_end - node.byte_start);
        if (item.shape == IdxShape::Pose) {
            const auto p = um(item.points.front());
            moves.push_back({{}, id, p.x, p.y, item.angle / 1000.0,
                             item.back ? PlacementSide::Back : PlacementSide::Front, {}});
            const auto* height = height_field(node);
            if (!height || !item.height || scaled(height->number_at(2)) == item.height) continue;
            const auto& value = height->items.at(2);
            raw.replace(value.byte_start - node.byte_start, value.byte_end - value.byte_start,
                        quote_kicad_string(mm(item.height)));
        } else {
            const auto points = vertices(node);
            std::map<std::size_t, std::pair<std::size_t, std::string>> changes;
            for (std::size_t j = 0; j < points.size(); ++j) {
                const auto& pt = *points[j];
                const auto [x, y] = item.points.at(j);
                changes.emplace(pt.items[1].byte_start - node.byte_start,
                    std::pair{pt.items[2].byte_end - pt.items[1].byte_start, mm(x) + " " + mm(y)});
            }
            for (auto it = changes.rbegin(); it != changes.rend(); ++it)
                raw.replace(it->first, it->second.first, it->second.second);
        }
        edits.replace_top_level_raw.emplace_back(n, std::move(raw));
    }
    copy.files.board = pcb.write_with_edits(edits);
    if (!moves.empty()) {
        auto result = apply_placement_moves_to_pcb_text(copy.files.board, moves);
        require(result.ok, result.errors.empty() ? "Cannot apply the IDX pose." : result.errors.front());
        copy.files.board = std::move(result.pcb_text);
    }
    return copy;
}

Box rectangle(IdxPoint a, IdxPoint b) {
    Box result;
    result.add(um(a));
    result.add(um(b));
    return result;
}

bool contains(const Box& outer, const Box& inner) {
    return outer.contains({inner.x0, inner.y0}) && outer.contains({inner.x1, inner.y1});
}

void fit(const IdxRevision& r, const PlacementBoard& board, const IdxItems& items) {
    require(board.has_outline() && board.warnings.empty(), "Incomplete IDX board outline.");
    if (const auto report = check_placement_legality(board); !report.legal) {
        const auto* first = report.first_error();
        throw std::invalid_argument(first ? first->detail : "Invalid IDX placement.");
    }
    if (r.enclosure)
        require(contains(rectangle(r.enclosure->low, r.enclosure->high), board.outline_bbox()),
                "The board exceeds the enclosure.");
    for (const auto& part : board.parts) {
        const auto& item = items.at(part.uuid);
        if (item.kind == IdxKind::MountingHole) continue;
        if (!r.enclosure && r.regions.empty()) continue;
        const auto box = part.assembly_envelope().bbox_um;
        require(!box.empty(), "Missing component envelope for " + part.uuid);
        if (r.enclosure) {
            const auto& e = *r.enclosure;
            require(contains(rectangle(e.low, e.high), box) && item.height > 0 &&
                    item.height <= (item.back ? e.back_height : e.front_height),
                    "Cannot verify enclosure fit for " + part.uuid);
        }
        for (const auto& [id, area] : r.regions) {
            const auto bounds = rectangle(area.points.at(0), area.points.at(1));
            const bool overlap = box.x0 <= bounds.x1 && box.x1 >= bounds.x0 &&
                                 box.y0 <= bounds.y1 && box.y1 >= bounds.y0;
            if (area.kind == IdxKind::Keepin) require(contains(bounds, box), "Outside keepin " + id);
            else if (overlap)
                require(area.kind == IdxKind::HeightKeepout && item.height > 0 && item.height <= area.height,
                        "Component intersects restricted region " + id);
        }
    }
}

IdxRevision candidate(const IdxRevision& current, const IdxItems& selected) {
    auto copy = edit(current, selected);
    const auto pcb = read_kicad_pcb(copy.files.board);
    const auto placement = extract_placement_board(pcb);
    const auto result = objects(copy, pcb, placement);
    for (const auto& [id, change] : selected) {
        auto after = result.at(id);
        after.source = change.source;
        require(after == change && !after.locked, "IDX write-back mismatch for " + id);
    }
    fit(copy, placement, result);
    return copy;
}

void verify(const IdxRevision& current, IdxRevision& copy, const ZoneRefillRunner& runner) {
    const auto old = check_saved_board(current.files, runner);
    ZoneRefillPreview after(copy.files);
    if (!after.affected_zones().empty()) {
        const auto staged = after.begin().run(runner);
        require(staged.status() == ZoneRefillStatus::Verified, staged.reason());
        require(after.apply(staged), "Stale IDX clearance check.");
        copy.files.board = after.saved_bytes();
    }
    const auto fresh = check_saved_board(copy.files, runner);
    require(std::includes(old.violations.begin(), old.violations.end(), fresh.violations.begin(), fresh.violations.end()) &&
            std::includes(old.opens.begin(), old.opens.end(), fresh.opens.begin(), fresh.opens.end()),
            "KiCad found a new violation or open connection.");
}

IdxReview compare(const IdxMessage& base, const IdxRevision& current, const IdxMessage& proposal) {
    require(proposal.type == IdxType::SendChanges && current.sequence == base.sequence &&
            context(current) == base.base_sha256 &&
            idx_json(idx_propose(base, proposal.transaction, proposal.items)) == idx_json(proposal),
            "Stale IDX baseline, sequence, rules or proposal.");
    const auto now = idx_baseline(current, base.transaction, base.version);
    IdxReview review;
    for (const auto& [id, proposed] : proposal.items) {
        auto& row = review[id];
        row.base = base.items.at(id);
        row.proposed = proposed;
        if (now.items.contains(id)) row.current = now.items.at(id);
        if (!row.current || *row.current != row.base) row.conflict = "Concurrent board edit.";
        else if (row.base.locked) row.conflict = "The object is locked.";
    }
    return review;
}

IdxMessage reply(const IdxMessage& proposal, const IdxDecisions& decisions) {
    auto result = proposal;
    result.type = IdxType::Response;
    result.proposal_sha256 = input_sha256(idx_json(proposal));
    result.decisions = decisions;
    return result;
}

}  // namespace

IdxMessage idx_baseline(const IdxRevision& revision, std::string transaction, std::string version) {
    const auto pcb = read_kicad_pcb(revision.files.board);
    IdxMessage m;
    m.version = std::move(version);
    m.transaction = std::move(transaction);
    m.board_sha256 = input_sha256(pcb.raw_text);
    m.base_sha256 = context(revision);
    m.sequence = revision.sequence;
    m.items = objects(revision, pcb, extract_placement_board(pcb));
    idx_json(m);
    return m;
}

IdxMessage idx_propose(const IdxMessage& base, std::string transaction, const IdxItems& proposed) {
    require(base.type == IdxType::Baseline && base.sequence < std::numeric_limits<int>::max() &&
            base.transaction != transaction, "Invalid IDX predecessor or transaction.");
    IdxMessage m;
    m.type = IdxType::SendChanges;
    m.version = base.version;
    m.transaction = std::move(transaction);
    m.board_sha256 = base.board_sha256;
    m.base_sha256 = input_sha256(idx_json(base));
    m.sequence = base.sequence + 1;
    for (const auto& [id, item] : proposed) {
        require(base.items.contains(id), "Unknown IDX object " + id);
        const auto& old = base.items.at(id);
        if (old == item) continue;
        compatible(old, item);
        m.items.emplace(id, item);
    }
    idx_json(m);
    return m;
}

IdxReview idx_review(const IdxMessage& base, const IdxRevision& current, const IdxMessage& proposal) {
    auto review = compare(base, current, proposal);
    IdxItems independent;
    for (auto& [id, row] : review) {
        if (!row.conflict.empty()) continue;
        try {
            candidate(current, {{id, row.proposed}});
            independent.emplace(id, row.proposed);
        } catch (const std::invalid_argument& error) {
            row.conflict = error.what();
        }
    }
    // Two moves can be legal in isolation and put both parts in the same space.
    if (independent.size() > 1) {
        const auto combined = edit(current, independent);
        const auto board = extract_placement_board_from_text(combined.files.board);
        const auto report = check_placement_legality(board);
        for (const auto& v : report.violations) {
            if (v.kind != PlacementViolationKind::CourtyardOverlap) continue;
            for (const auto* id : {&v.part_uuid, &v.other_uuid})
                if (independent.contains(*id)) review.at(*id).conflict = v.detail;
        }
    }
    return review;
}

IdxResult idx_stage(const IdxMessage& base, const IdxRevision& current, const IdxMessage& proposal,
                    const IdxDecisions& decisions, const ZoneRefillRunner& runner) {
    const auto review = compare(base, current, proposal);
    auto response = reply(proposal, decisions);
    idx_json(response);
    IdxItems selected;
    for (const auto& [id, row] : review) {
        if (decisions.at(id) == IdxDecision::Reject) continue;
        require(row.conflict.empty(), id + ": " + row.conflict);
        selected.emplace(id, row.proposed);
    }
    if (selected.empty()) return {current, std::move(response)};
    auto staged = candidate(current, selected);
    verify(current, staged, runner);
    staged.sequence = proposal.sequence;
    return {std::move(staged), std::move(response)};
}

IdxRevision idx_apply_response(const IdxMessage& base, const IdxRevision& current,
                               const IdxMessage& proposal, const IdxMessage& response,
                               const ZoneRefillRunner& runner) {
    require(idx_json(response) == idx_json(reply(proposal, response.decisions)) &&
            idx_json(idx_baseline(current, base.transaction, base.version)) == idx_json(base),
            "Stale IDX response or proposal.");
    return idx_stage(base, current, proposal, response.decisions, runner).staged;
}

}  // namespace kr
