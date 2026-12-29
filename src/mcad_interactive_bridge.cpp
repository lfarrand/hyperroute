// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mcad_interactive_bridge.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace kr {
namespace {

using Wide = std::int64_t;
using Json = detail::JsonValue;
using Kind = Json::Kind;
using std::to_string;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

int narrow(Wide n) {
    require(n >= std::numeric_limits<int>::min() && n <= std::numeric_limits<int>::max(),
            "Coordinate out of range");
    return static_cast<int>(n);
}

std::string quote(std::string_view text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        require(c >= 32 && c <= 126, "Expected printable ASCII");
        if (c == '"' || c == '\\') out += '\\';
        out += static_cast<char>(c);
    }
    return out + '"';
}

std::string side(McadSide value) {
    return value == McadSide::ECAD ? "ECAD" : "MCAD";
}

std::string point(IdxPoint p) {
    return "[" + to_string(p.x) + "," + to_string(p.y) + "]";
}

std::string rect(McadRect r) {
    return "[" + point(r.low) + "," + point(r.high) + "]";
}

std::string xyz(const std::array<Wide, 3>& p) {
    return "[" + to_string(p[0]) + "," + to_string(p[1]) + "," + to_string(p[2]) + "]";
}

Wide origin_nm(double value) {
    require(std::abs(value) <= 1000000, "Invalid datum coordinate");
    const auto nm = std::llround(value * 1000000);
    require(static_cast<double>(nm) / 1000000 == value, "Datum needs whole nanometres");
    return nm;
}

std::string datum_json(const McadDatum& d) {
    std::string origin;
    for (auto coord : d.origin_mm) {
        if (!origin.empty()) origin += ',';
        const auto nm = origin_nm(coord);
        if (nm < 0) origin += '-';
        origin += to_string(std::abs(nm) / 1000000);
        const auto fraction = std::abs(nm) % 1000000;
        if (fraction) origin += "." + to_string(1000000 + fraction).substr(1);
    }
    return R"({"origin_mm":[)" + origin + R"(],"quarter_turns":)" + to_string(d.quarter_turns) +
           R"(,"unit":)" + quote(d.unit) + R"(,"Z_up_handedness":)" + quote(d.Z_up_handedness) + "}";
}

std::string geometry(const IdxItem& item) {
    std::string pts;
    for (auto p : item.points) {
        if (!pts.empty()) pts += ',';
        pts += point(p);
    }
    return R"({"points_nm":[)" + pts + R"(],"angle_mdeg":)" + to_string(item.angle) +
           R"(,"height_nm":)" + to_string(item.height) + R"(,"drill_nm":)" + to_string(item.drill) + "}";
}

std::string delta_json(const McadDelta& delta) {
    if (auto move = std::get_if<MoveComponent>(&delta)) return point(move->offset_nm);
    if (auto rotate = std::get_if<RotateComponent>(&delta)) return to_string(rotate->delta_mdeg);
    if (auto outline = std::get_if<EditBoardOutline>(&delta)) return rect(outline->bounds_nm);
    if (auto hole = std::get_if<EditMountingHole>(&delta)) return point(hole->offset_nm);
    if (auto keepout = std::get_if<EditKeepoutRegion>(&delta)) return rect(keepout->bounds_nm);
    if (auto zone = std::get_if<SetMaxHeightZone>(&delta)) return to_string(zone->height_nm);
    const auto& focus = std::get<HighlightSelection>(delta).focus;
    return focus ? "[" + xyz(focus->low_nm) + "," + xyz(focus->high_nm) + "]" : "null";
}

std::string review_json(const McadReview& r) {
    constexpr std::array names{"MoveComponent", "RotateComponent", "EditBoardOutline", "EditMountingHole",
                               "EditKeepoutRegion", "SetMaxHeightZone", "HighlightSelection"};
    constexpr std::array states{"PROPOSED", "ACCEPTED", "REJECTED", "COUNTER_PROPOSED", "APPLIED_VERIFIED",
                                "ROLLED_BACK", "STALE_BASELINE"};
    const auto& p = r.request;
    auto out = R"({"proposal_id":)" + quote(p.proposal_id) + R"(,"author_side":)" + quote(side(p.author_side)) +
               R"(,"baseline_sha256":)" + quote(p.baseline_sha256) + R"(,"target":)" + quote(p.target) +
               R"(,"rationale":)" + quote(p.rationale) + R"(,"kind":)" + quote(names.at(p.delta.index())) +
               R"(,"delta":)" + delta_json(p.delta) +
               R"(,"counter_to":)" + quote(p.counter_to) + R"(,"state":)" + quote(states.at(static_cast<size_t>(r.state))) +
               R"(,"reason":)" + quote(r.reason) + R"(,"before":)" + geometry(r.before) +
               R"(,"proposed":)" + geometry(r.proposed);
    if (!p.override_lock_ack.empty()) out += R"(,"ack_sha256":)" + quote(input_sha256(p.override_lock_ack));
    if (r.interference)
        out += R"(,"obstacle":)" + quote(r.interference->obstacle) +
               R"(,"overlap_nm":)" + rect(r.interference->overlap_nm);
    if (r.counter_offset_nm) out += R"(,"counter_offset_nm":)" + point(*r.counter_offset_nm);
    if (r.focus)
        out += R"(,"refdes":)" + quote(r.refdes) + R"(,"focus_nm":[)" + xyz(r.focus->low_nm) +
               "," + xyz(r.focus->high_nm) + "]";
    return out + "}";
}

IdxPoint plus(IdxPoint p, IdxPoint q) {
    return {narrow(Wide(p.x) + q.x), narrow(Wide(p.y) + q.y)};
}

void valid(McadRect r) {
    require(r.low.x < r.high.x && r.low.y < r.high.y, "Invalid rectangle");
}

std::vector<IdxPoint> corners(McadRect r) {
    valid(r);
    return {r.low, {r.high.x, r.low.y}, r.high, {r.low.x, r.high.y}};
}

McadRect bounds(const McadHostSession& h, const std::string& id, const IdxItem& item) {
    auto p = item.points.at(0);
    if (item.shape == IdxShape::Pose) {
        const int radius = item.drill / 2 + item.drill % 2;
        IdxPoint half{radius, radius};
        if (item.kind == IdxKind::Component) {
            const auto& part = h.parts.at(id);
            half = part.half_size_nm;
            require(half.x > 0 && half.y > 0 && item.angle % 90000 == 0, "Unsupported courtyard");
            if (item.angle % 180000 != 0) std::swap(half.x, half.y);
        }
        return {plus(p, {-half.x, -half.y}), plus(p, half)};
    }
    McadRect box{p, item.points.at(item.kind == IdxKind::Keepout ? 2 : 1)};
    valid(box);
    if (item.kind == IdxKind::Keepout)
        require(item.points == corners(box), "Expected rectangular keepout");
    else
        require(item.shape == IdxShape::Rect &&
                (item.kind == IdxKind::Outline || item.kind == IdxKind::HeightKeepout), "Unsupported region");
    return box;
}

McadFocus camera(const McadHostSession& h, const std::string& id, const IdxItem& item) {
    const auto b = bounds(h, id, item);
    auto transform = [&](IdxPoint p, int z) {
        Wide x = p.x, y = -Wide(p.y);
        for (int i = 0; i < h.datum.quarter_turns; ++i) {
            const Wide old_x = x;
            x = -y;
            y = old_x;
        }
        const auto& o = h.datum.origin_mm;
        return std::array<Wide, 3>{x + origin_nm(o[0]), y + origin_nm(o[1]), z + origin_nm(o[2])};
    };
    McadFocus focus{transform(b.low, item.back ? -item.height : 0), transform(b.high, item.back ? 0 : item.height)};
    for (int i = 0; i < 3; ++i)
        if (focus.low_nm[i] > focus.high_nm[i]) std::swap(focus.low_nm[i], focus.high_nm[i]);
    return focus;
}

// Include the immutable electrical context and host envelopes, exclude message
// sequence, transaction ID and the digest field itself from the content hash.
std::string canonical(const McadHostSession& h, IdxMessage board) {
    board.sequence = 1;
    board.transaction = "content";
    board.board_sha256 = std::string(64, '0');
    auto bytes = idx_json(board) + to_string(h.clearance_nm);
    for (const auto& [id, part] : h.parts)
        bytes += "P" + quote(id) + quote(part.refdes) + point(part.half_size_nm);
    for (const auto& [id, box] : h.copper_nm) bytes += "C" + quote(id) + rect(box);
    return input_sha256(bytes);
}

std::optional<McadRect> overlap(McadRect a, McadRect b, int gap) {
    McadRect hit{{narrow(std::max<Wide>(a.low.x, Wide(b.low.x) - gap)),
                  narrow(std::max<Wide>(a.low.y, Wide(b.low.y) - gap))},
                 {narrow(std::min<Wide>(a.high.x, Wide(b.high.x) + gap)),
                  narrow(std::min<Wide>(a.high.y, Wide(b.high.y) + gap))}};
    if (hit.low.x >= hit.high.x || hit.low.y >= hit.high.y) return {};
    return hit;
}

struct Hit {
    McadInterference witness;
    McadRect obstacle;
    bool edge = false;
};

// Return one actual strip of the envelope outside the board. At a corner
// there can be two such strips. The correction must satisfy both axes.
std::optional<McadRect> outside(McadRect inner, McadRect outer) {
    if (inner.low.x < outer.low.x)
        inner.high.x = std::min(inner.high.x, outer.low.x);
    else if (inner.high.x > outer.high.x)
        inner.low.x = std::max(inner.low.x, outer.high.x);
    else if (inner.low.y < outer.low.y)
        inner.high.y = std::min(inner.high.y, outer.low.y);
    else if (inner.high.y > outer.high.y)
        inner.low.y = std::max(inner.low.y, outer.high.y);
    else
        return {};
    return inner;
}

std::optional<Hit> collision(const McadHostSession& h, const IdxItems& items, const std::string& id) {
    const auto& item = items.at(id);
    const auto box = bounds(h, id, item);
    auto inspect = [&](const std::string& other, McadRect b, IdxKind kind, int height) -> std::optional<Hit> {
        if (item.kind == IdxKind::Outline || kind == IdxKind::Outline) {
            const auto inner = item.kind == IdxKind::Outline ? b : box;
            const auto outer = item.kind == IdxKind::Outline ? box : b;
            if (auto strip = outside(inner, outer)) return Hit{{other, *strip}, b, true};
            return {};
        }
        if (item.kind == IdxKind::HeightKeepout || kind == IdxKind::HeightKeepout) {
            const bool zone = item.kind == IdxKind::HeightKeepout;
            const int part = zone ? height : item.height;
            if ((zone ? kind : item.kind) != IdxKind::Component || (part > 0 && part <= (zone ? item.height : height)))
                return {};
        }
        const auto hit = overlap(box, b, h.clearance_nm);
        if (hit) return Hit{{other, *hit}, b};
        return {};
    };
    for (const auto& [other, obj] : items) {
        if (other == id) continue;
        if (auto hit = inspect(other, bounds(h, other, obj), obj.kind, obj.height)) return hit;
    }
    for (const auto& [other, b] : h.copper_nm)
        if (auto hit = inspect(other, b, IdxKind::Cutout, 0)) return hit;
    return {};
}

// Prefer the shortest axis translation, then signed X and Y for ties.
// A corner outside the board needs a single two-axis correction instead.
std::vector<std::pair<Wide, Wide>> offsets(McadRect box, const Hit& hit, Wide gap) {
    const auto b = hit.obstacle;
    if (hit.edge) {
        auto inward = [](int low, int high, int min, int max) -> Wide {
            if (low < min) return Wide(min) - low;
            if (high > max) return Wide(max) - high;
            return 0;
        };
        return {{inward(box.low.x, box.high.x, b.low.x, b.high.x),
                 inward(box.low.y, box.high.y, b.low.y, b.high.y)}};
    }
    std::vector<std::pair<Wide, Wide>> result{
        {b.low.x - gap - box.high.x, 0}, {b.high.x + gap - box.low.x, 0},
        {0, b.low.y - gap - box.high.y}, {0, b.high.y + gap - box.low.y}};
    std::sort(result.begin(), result.end(), [](auto a, auto b) {
        auto key = [](auto p) { return std::tuple{std::abs(p.first) + std::abs(p.second), p}; };
        return key(a) < key(b);
    });
    return result;
}

IdxItem changed(const IdxItem& original, const McadDelta& delta) {
    auto next = original;
    auto expect = [&](IdxKind kind) { require(next.kind == kind, "Wrong target kind"); };
    if (auto move = std::get_if<MoveComponent>(&delta)) {
        expect(IdxKind::Component);
        next.points.front() = plus(next.points.front(), move->offset_nm);
    } else if (auto rotation = std::get_if<RotateComponent>(&delta)) {
        expect(IdxKind::Component);
        require(rotation->delta_mdeg % 90000 == 0 && rotation->delta_mdeg % 360000 != 0, "Expected a quarter turn");
        const auto angle = Wide(next.angle) + rotation->delta_mdeg;
        next.angle = static_cast<int>((angle % 360000 + 360000) % 360000);
    } else if (auto outline = std::get_if<EditBoardOutline>(&delta)) {
        expect(IdxKind::Outline);
        next.points = {outline->bounds_nm.low, outline->bounds_nm.high};
    } else if (auto hole = std::get_if<EditMountingHole>(&delta)) {
        expect(IdxKind::MountingHole);
        next.points.front() = plus(next.points.front(), hole->offset_nm);
    } else if (auto keepout = std::get_if<EditKeepoutRegion>(&delta)) {
        expect(IdxKind::Keepout);
        next.points = corners(keepout->bounds_nm);
    } else {
        expect(IdxKind::HeightKeepout);
        next.height = std::get<SetMaxHeightZone>(delta).height_nm;
        require(next.height > 0, "Invalid height");
    }
    require(next != original, "Empty change");
    return next;
}

IdxItem effective(const McadReview& r) {
    auto result = r.proposed;
    if (r.counter_offset_nm) result.points.front() = plus(result.points.front(), *r.counter_offset_nm);
    return result;
}

bool pending(McadState state) {
    return state == McadState::PROPOSED || state == McadState::COUNTER_PROPOSED || state == McadState::ACCEPTED;
}

}  // namespace

McadInteractiveBridge::McadInteractiveBridge(McadHostSession& host, VerifyLock verify)
    : host_(host), observed_(host), verify_(std::move(verify)) {
    const auto& h = host_;
    require(h.board.type == IdxType::Baseline && h.clearance_nm >= 0, "Invalid assembly");
    // A commit event includes a full baseline and up to one delta per object.
    require(idx_json(h.board).size() <= (worker::max_frame_bytes - 4096) / 2, "Assembly exceeds IPC limit");
    require(h.datum.unit == "mm" && h.datum.Z_up_handedness == "right" &&
            h.datum.quarter_turns >= 0 && h.datum.quarter_turns < 4, "Unsupported datum");
    for (double coordinate : h.datum.origin_mm) origin_nm(coordinate);
    std::set<std::string> ids;
    for (const auto& [id, box] : h.copper_nm) {
        valid(box);
        quote(id);
        require(!id.empty() && id.size() <= 128, "Missing obstacle ID");
        ids.insert(id);
    }
    int outlines = 0;
    for (const auto& [id, item] : h.board.items) {
        require(ids.insert(id).second, "Duplicate identity");
        if (item.kind == IdxKind::Outline) ++outlines;
        bounds(h, id, item);
    }
    require(outlines == 1, "Expected one board outline");
    for (const auto& [id, part] : h.parts) {
        quote(part.refdes);
        require(h.board.items.at(id).kind == IdxKind::Component && !part.refdes.empty() && part.refdes.size() <= 128 &&
                (part.refdes == id || ids.insert(part.refdes).second), "Ambiguous reference");
    }
}

void McadInteractiveBridge::handshake(std::string_view host, std::string_view sha, const McadDatum& datum) {
    require(host == "127.0.0.1" || host == "::1" || host == "localhost" || host == "ipc",
            "Local transport required");
    require(!connected_ && sha == observed_.board.board_sha256 && datum == observed_.datum,
            "Baseline or datum mismatch");
    require(unchanged(), "Host changed");
    events_.push_back(R"({"handshake":)" + datum_json(datum) + R"(,"baseline":)" + idx_json(host_.board) + "}");
    connected_ = true;
}

void McadInteractiveBridge::transition(McadReview& r, McadState state, std::string reason) {
    r.state = state;
    r.reason = std::move(reason);
    events_.push_back(review_json(r));
}

void McadInteractiveBridge::expire_pending() {
    for (auto& [id, row] : reviews_)
        if (pending(row.state)) transition(row, McadState::STALE_BASELINE, "Board revision changed");
}

bool McadInteractiveBridge::unchanged() const {
    const auto& a = host_.board;
    const auto& b = observed_.board;
    return host_.datum == observed_.datum && host_.parts == observed_.parts &&
           host_.copper_nm == observed_.copper_nm && host_.clearance_nm == observed_.clearance_nm &&
           a.items == b.items && a.type == b.type && a.version == b.version &&
           a.transaction == b.transaction && a.sequence == b.sequence && a.board_sha256 == b.board_sha256 &&
           a.base_sha256 == b.base_sha256 && a.proposal_sha256 == b.proposal_sha256 && a.decisions == b.decisions;
}

void McadInteractiveBridge::check_host() {
    require(connected_, "Handshake required");
    if (!unchanged()) {
        expire_pending();
        throw std::invalid_argument("Host instance, datum or revision changed");
    }
}

bool McadInteractiveBridge::authorized(const McadReview& r) const {
    return !r.before.locked || (!r.request.override_lock_ack.empty() && verify_ && verify_(r.request));
}

IdxItems McadInteractiveBridge::accepted_items() const {
    auto items = observed_.board.items;
    for (const auto& [id, row] : reviews_)
        if (row.state == McadState::ACCEPTED) items.at(row.request.target) = effective(row);
    return items;
}

void McadInteractiveBridge::preview(McadReview& r) {
    auto items = accepted_items();
    const auto& target = r.request.target;
    auto& next = items.at(target);
    next = r.proposed;
    const auto hit = collision(host_, items, target);
    if (!hit) return;
    r.interference = hit->witness;
    // A signed exception covers exactly one pose. Never extend it to a suggestion.
    if (!next.locked && (std::holds_alternative<MoveComponent>(r.request.delta) ||
                         std::holds_alternative<EditMountingHole>(r.request.delta))) {
        const auto box = bounds(host_, target, next);
        for (const auto& [x, y] : offsets(box, *hit, host_.clearance_nm)) {
            try {
                IdxPoint d{narrow(x), narrow(y)};
                next.points.front() = plus(r.proposed.points.front(), d);
                if (next != r.before && !collision(host_, items, target)) {
                    r.counter_offset_nm = d;
                    transition(r, McadState::COUNTER_PROPOSED, "Clearance offset requires approval");
                    return;
                }
            } catch (const std::invalid_argument&) {
                // The suggestion does not fit the IDX coordinate range.
            }
        }
    }
    transition(r, McadState::REJECTED, "Interference");
}

const McadReview& McadInteractiveBridge::propose(McadProposal p) {
    check_host();
    require(!p.proposal_id.empty() && !reviews_.contains(p.proposal_id) && !p.rationale.empty(),
            "Missing rationale or duplicate proposal ID");
    for (const auto* s : {&p.proposal_id, &p.rationale, &p.target, &p.baseline_sha256, &p.counter_to}) {
        require(s->size() <= 4096, "Field too long");
        quote(*s);
    }
    McadReview row;
    const auto& items = observed_.board.items;
    if (p.baseline_sha256 != observed_.board.board_sha256) {
        auto& stale = reviews_[p.proposal_id];
        stale.request = std::move(p);
        transition(stale, McadState::STALE_BASELINE, "Baseline mismatch");
        return stale;
    }
    const auto* highlight = std::get_if<HighlightSelection>(&p.delta);
    if (highlight && highlight->focus) {
        require(p.target.empty(), "Choose focus or identity");
        for (const auto& [id, item] : items) {
            if (camera(host_, id, item) != *highlight->focus) continue;
            require(p.target.empty(), "Ambiguous focus");
            p.target = id;
        }
    }
    for (const auto& [id, part] : host_.parts) {
        if (part.refdes == p.target) p.target = id;
        if (p.target == id) row.refdes = part.refdes;
    }
    row.request = p;
    require(items.contains(p.target), "Missing linked instance");
    row.before = items.at(p.target);
    row.proposed = highlight ? row.before : changed(row.before, p.delta);
    bounds(host_, p.target, row.proposed);
    if (highlight) {
        require(p.counter_to.empty(), "Selection cannot counter an edit");
        row.focus = camera(host_, p.target, row.before);
        auto& result = reviews_.emplace(p.proposal_id, row).first->second;
        transition(result, McadState::APPLIED_VERIFIED, "Selection");
        return result;
    }
    McadReview* parent = nullptr;
    if (!p.counter_to.empty()) {
        parent = &reviews_.at(p.counter_to);
        require((parent->state == McadState::PROPOSED || parent->state == McadState::COUNTER_PROPOSED) &&
                parent->request.author_side != p.author_side && parent->request.target == p.target,
                "Invalid counter-proposal");
    }
    const bool permitted = authorized(row);
    auto& result = reviews_.emplace(p.proposal_id, std::move(row)).first->second;
    transition(result, McadState::PROPOSED, "");
    if (!permitted) {
        transition(result, McadState::REJECTED, "ECAD lock");
        return result;
    }
    for (const auto& [id, other] : reviews_) {
        if (&other != &result && &other != parent && pending(other.state) && other.request.target == p.target) {
            transition(result, McadState::REJECTED, "Concurrent edit");
            return result;
        }
    }
    preview(result);
    if (parent && pending(result.state)) {
        transition(*parent, McadState::REJECTED, "Superseded by " + p.proposal_id);
        if (result.state == McadState::PROPOSED)
            transition(result, McadState::COUNTER_PROPOSED, "Alternative to " + p.counter_to);
    }
    return result;
}

const McadReview& McadInteractiveBridge::review(const std::string& id) const {
    return reviews_.at(id);
}

const McadReview& McadInteractiveBridge::decide(const std::string& id, McadSide reviewer, IdxDecision decision) {
    check_host();
    auto& row = reviews_.at(id);
    require((row.state == McadState::PROPOSED || row.state == McadState::COUNTER_PROPOSED) &&
            reviewer != row.request.author_side, "Invalid review transition");
    if (decision == IdxDecision::Accept) {
        auto items = accepted_items();
        items.at(row.request.target) = effective(row);
        if (auto hit = collision(host_, items, row.request.target)) {
            row.interference = hit->witness;
            transition(row, McadState::REJECTED, "Concurrent interference");
            return row;
        }
    }
    transition(row, decision == IdxDecision::Accept ? McadState::ACCEPTED : McadState::REJECTED, side(reviewer));
    return row;
}

std::string McadInteractiveBridge::commit(const std::vector<std::string>& ids) {
    check_host();
    require(!ids.empty(), "No changes selected");
    auto next = observed_.board;
    IdxItems changes;
    for (const auto& id : ids) {
        const auto& row = review(id);
        require(row.state == McadState::ACCEPTED && row.request.baseline_sha256 == next.board_sha256 &&
                authorized(row), "Unapproved change");
        const auto [it, unique] = changes.emplace(row.request.target, effective(row));
        require(unique, "Duplicate transaction target");
        next.items.at(it->first) = it->second;
    }
    for (const auto& [id, item] : changes)
        require(!collision(host_, next.items, id), "Selected changes conflict");

    auto tx = "sync-" + to_string(events_.size());
    if (tx == next.transaction) tx += "-next";
    const auto delta = idx_propose(observed_.board, tx, changes);
    next.sequence = delta.sequence;
    next.transaction = tx;
    next.board_sha256 = canonical(host_, next);
    const auto archive = idx_json(next);
    require(archive.size() <= (worker::max_frame_bytes - 4096) / 2, "Assembly exceeds IPC limit");
    const auto event = R"({"commit":)" + idx_json(delta) + R"(,"baseline":)" + archive + "}";
    require(read_idx_json(archive).items == next.items, "IDX read-back mismatch");
    check_host();
    undo_ = observed_.board;
    applied_ = ids;
    observed_.board = next;
    host_.board = std::move(next);
    events_.push_back(event);
    for (const auto& id : ids) transition(reviews_.at(id), McadState::APPLIED_VERIFIED, tx);
    expire_pending();
    return host_.board.board_sha256;
}

std::string McadInteractiveBridge::rollback() {
    check_host();
    require(undo_.has_value(), "Nothing to roll back");
    observed_.board = *undo_;
    host_.board = std::move(*undo_);
    undo_.reset();
    events_.push_back(R"({"rollback":)" + idx_json(host_.board) + "}");
    for (const auto& id : applied_) transition(reviews_.at(id), McadState::ROLLED_BACK, host_.board.transaction);
    expire_pending();
    return host_.board.board_sha256;
}

std::optional<IdxMessage> McadInteractiveBridge::sync(std::string_view known_sha256) {
    check_host();
    if (known_sha256 == host_.board.board_sha256) return {};
    return host_.board;
}

std::string McadInteractiveBridge::transcript_json() const {
    std::string out = R"({"schema":"mcad-review-1","events":[)";
    for (const auto& event : events_) {
        if (out.back() != '[') out += ',';
        out += event;
    }
    return out + "]}";
}

namespace {

const Json& field(const Json& obj, const char* key, Kind kind) {
    auto it = obj.obj_val.find(key);
    require(it != obj.obj_val.end() && it->second.kind == kind, "Missing or mistyped field");
    return it->second;
}

const std::string& text(const Json& obj, const char* key) {
    return field(obj, key, Kind::String).str_val;
}

int integer(const Json& number) {
    require(number.is_int, "Expected integer");
    return narrow(number.int_val);
}

const std::vector<Json>& array(const Json& value, size_t count) {
    require(value.arr_val.size() == count, "Wrong array length");
    return value.arr_val;
}

IdxPoint xy(const Json& value) {
    const auto& a = array(value, 2);
    return {integer(a[0]), integer(a[1])};
}

std::array<Wide, 3> triple(const Json& value) {
    const auto& a = array(value, 3);
    require(a[0].is_int && a[1].is_int && a[2].is_int, "Expected integer coordinates");
    return {a[0].int_val, a[1].int_val, a[2].int_val};
}

McadDelta parse_delta(const Json& p) {
    const auto& kind = text(p, "kind");
    const auto& d = p.obj_val.at("delta");
    if (kind == "MoveComponent") return MoveComponent{xy(d)};
    if (kind == "RotateComponent") return RotateComponent{integer(d)};
    if (kind == "EditMountingHole") return EditMountingHole{xy(d)};
    if (kind == "SetMaxHeightZone") return SetMaxHeightZone{integer(d)};
    if (kind == "HighlightSelection") {
        if (d.kind == Kind::Null) return HighlightSelection{};
        const auto& a = array(d, 2);
        return HighlightSelection{McadFocus{triple(a[0]), triple(a[1])}};
    }
    const auto& a = array(d, 2);
    const McadRect box{xy(a[0]), xy(a[1])};
    if (kind == "EditBoardOutline") return EditBoardOutline{box};
    require(kind == "EditKeepoutRegion", "Unknown change");
    return EditKeepoutRegion{box};
}

}  // namespace

std::string McadInteractiveBridge::rpc(McadSide peer, std::string_view request) {
    std::string id = "null";
    int code = -32700;
    try {
        worker::check_frame_size(request.size());
        Json root;
        std::string error;
        require(detail::StrictJsonParser(request).parse(root, error), "Parse error");
        code = -32600;
        require(root.obj_val.size() == 4 && text(root, "jsonrpc") == "2.0", "Invalid request");
        const auto& method = text(root, "method");
        const auto& p = field(root, "params", Kind::Object);
        require(text(root, "id").size() <= 128, "Invalid request ID");
        id = quote(text(root, "id"));
        code = -32602;
        auto count = [&](size_t n) { require(p.obj_val.size() == n, "Unexpected parameters"); };
        std::string result;
        if (method == "handshake") {
            count(6);
            const auto& o = array(field(p, "origin_mm", Kind::Array), 3);
            McadDatum datum;
            for (size_t i = 0; i < o.size(); ++i) {
                require(o[i].kind == Kind::Number, "Expected numeric origin");
                datum.origin_mm[i] = o[i].num_val;
            }
            datum.quarter_turns = integer(p.obj_val.at("quarter_turns"));
            datum.unit = text(p, "unit");
            datum.Z_up_handedness = text(p, "Z_up_handedness");
            handshake(text(p, "host"), text(p, "baseline_sha256"), datum);
            result = quote(host_.board.board_sha256);
        } else if (method == "propose") {
            const bool ack = p.obj_val.contains("override_lock_ack");
            const bool counter = p.obj_val.contains("counter_to");
            count(7 + ack + counter);
            require(text(p, "author_side") == side(peer), "Wrong endpoint");
            result = review_json(propose({text(p, "proposal_id"), peer, text(p, "baseline_sha256"),
                                          text(p, "rationale"), text(p, "target"), parse_delta(p),
                                          ack ? text(p, "override_lock_ack") : "",
                                          counter ? text(p, "counter_to") : ""}));
        } else if (method == "accept" || method == "reject") {
            count(1);
            result = review_json(decide(text(p, "proposal_id"), peer,
                                        method == "accept" ? IdxDecision::Accept : IdxDecision::Reject));
        } else if (method == "commit" || method == "rollback") {
            require(peer == McadSide::ECAD && text(p, "baseline_sha256") == host_.board.board_sha256,
                    "ECAD approval and matching revision required");
            if (method == "commit") {
                count(2);
                std::vector<std::string> ids;
                for (const auto& key : field(p, "ids", Kind::Array).arr_val) {
                    require(key.kind == Kind::String, "Expected proposal ID");
                    ids.push_back(key.str_val);
                }
                result = quote(commit(ids));
            } else {
                count(1);
                result = quote(rollback());
            }
        } else if (method == "sync") {
            count(1);
            auto board = sync(text(p, "baseline_sha256"));
            result = board ? idx_json(*board) : "null";
        } else if (method == "poll") {
            count(1);
            check_host();
            const int cursor = integer(p.obj_val.at("cursor"));
            require(cursor >= 0 && static_cast<size_t>(cursor) <= events_.size(), "Invalid cursor");
            result = static_cast<size_t>(cursor) == events_.size() ? "null" : events_[cursor];
        } else {
            code = -32601;
            throw std::invalid_argument("Unknown method");
        }
        auto response = R"({"jsonrpc":"2.0","id":)" + id + R"(,"result":)" + result + "}";
        worker::check_frame_size(response.size());
        return response;
    } catch (const std::exception&) {
        return R"({"jsonrpc":"2.0","id":)" + id + R"(,"error":{"code":)" + to_string(code) +
               R"(,"message":"Invalid MCAD session request"}})";
    }
}

bool McadInteractiveBridge::serve_once(McadSide peer, worker::Pipe input, worker::Pipe output) {
    // Validate the actual transport independently of the peer's handshake.
    auto pipe_end = [](worker::Pipe handle, bool writer) {
#ifdef _WIN32
        DWORD flags = 0;
        return GetFileType(handle) == FILE_TYPE_PIPE && GetNamedPipeInfo(handle, &flags, nullptr, nullptr, nullptr) &&
               ((flags & PIPE_SERVER_END) != 0) != writer;
#else
        struct stat info{};
        return fstat(handle, &info) == 0 && S_ISFIFO(info.st_mode) &&
               (fcntl(handle, F_GETFL) & O_ACCMODE) == (writer ? O_WRONLY : O_RDONLY);
#endif
    };
    require(pipe_end(input, false) && pipe_end(output, true), "Expected inherited local pipes");
    auto request = worker::read_frame(input);
    if (!request) return false;
    worker::write_frame(output, rpc(peer, *request));
    return true;
}

}  // namespace kr
