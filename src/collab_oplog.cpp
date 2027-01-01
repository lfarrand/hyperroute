// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/collab_oplog.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <istream>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using namespace collab;
constexpr std::size_t max_text = 1024;
constexpr std::size_t hash_size = 64;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid collaboration data");
}

bool is_hash(std::string_view s) {
    return s.size() == hash_size && s.find_first_not_of("0123456789abcdef") == s.npos;
}

// Version one uses big-endian 64-bit integers and length-prefixed byte strings.
struct Writer {
    std::string bytes;

    void number(Tick n) {
        for (int i = 56; i >= 0; i -= 8) bytes.push_back(static_cast<char>((n >> i) & 255));
    }
    void text(std::string_view s) {
        require(s.size() <= max_text);
        number(s.size());
        bytes.append(s);
    }
    void id(std::string_view s) {
        require(!s.empty());
        text(s);
    }
    void point(Point p) {
        number(static_cast<Tick>(p.x));
        number(static_cast<Tick>(p.y));
    }
    void clearance(std::int64_t n) {
        require(n >= 0 && n <= std::numeric_limits<std::int64_t>::max() / 3);
        number(static_cast<Tick>(n));
    }
    void put(const AddTrack& t) {
        require(t.radius > 0 && t.a != t.b);
        id(t.net);
        id(t.layer);
        point(t.a);
        point(t.b);
        clearance(t.radius);
        clearance(t.clearance);
    }
    void put(RemoveTrack) {}
    void put(const AddVia& v) {
        require(v.radius > 0);
        id(v.net);
        point(v.centre);
        clearance(v.radius);
        clearance(v.clearance);
    }
    void put(MoveComponent m) { point(m.position); }
    void put(RotateComponent r) { number(static_cast<Tick>(r.millidegrees)); }
    void put(const UpdateNetProperty& p) {
        id(p.key);
        text(p.value);
    }
    void put(const EditZone& z) {
        require(z.low.x < z.high.x && z.low.y < z.high.y);
        id(z.net);
        id(z.layer);
        point(z.low);
        point(z.high);
        clearance(z.clearance);
    }
    void put(LockEntity l) { number(l.locked); }
    void put(const Undo& u) {
        require(is_hash(u.target_hash));
        text(u.target_hash);
    }
    void edit(const Edit& e) {
        id(e.entity);
        number(e.change.index());
        std::visit([&](const auto& change) { put(change); }, e.change);
    }
    void operation(const Operation& op) {
        const auto& [tick, peer, seq] = op.op_id;
        number(tick);
        id(peer);
        number(seq);
        number(op.parent_op_hashes.size());
        for (const auto& hash : op.parent_op_hashes) text(hash);
        edit(op.edit);
    }
};

struct Reader {
    std::string_view bytes;

    std::string_view take(std::size_t n) {
        require(n <= bytes.size());
        auto part = bytes.substr(0, n);
        bytes.remove_prefix(n);
        return part;
    }
    Tick number() {
        Tick value = 0;
        for (unsigned char c : take(8)) value = (value << 8) | c;
        return value;
    }
    std::int64_t integer() { return std::bit_cast<std::int64_t>(number()); }
    Point point() { return {integer(), integer()}; }
    std::size_t count(std::size_t limit) {
        const auto n = number();
        require(n <= limit);
        return static_cast<std::size_t>(n);
    }
    std::string text() { return std::string(take(count(max_text))); }
    Change change() {
        switch (number()) {
        case 0: return AddTrack{text(), text(), point(), point(), integer(), integer()};
        case 1: return RemoveTrack{};
        case 2: return AddVia{text(), point(), integer(), integer()};
        case 3: return MoveComponent{point()};
        case 4: return RotateComponent{integer()};
        case 5: return UpdateNetProperty{text(), text()};
        case 6: return EditZone{text(), text(), point(), point(), integer()};
        case 7: return LockEntity{count(1) != 0};
        case 8: return Undo{text()};
        default: throw std::invalid_argument("unknown layout operation");
        }
    }
    Operation operation() {
        OpId id{number(), text(), number()};
        std::vector<std::string> parents(count(CausalOpLog::max_peers));
        for (auto& parent : parents) parent = text();
        return {std::move(id), std::move(parents), {text(), change()}, text()};
    }
};

Tick sequence(const Clock& clock, const std::string& peer) {
    const auto it = clock.find(peer);
    return it == clock.end() ? 0 : it->second;
}

void join(Clock& clock, const Clock& other) {
    for (const auto& [peer, seq] : other) clock[peer] = std::max(clock[peer], seq);
}

bool observes(const Clock& clock, const OpId& id) {
    return sequence(clock, id.peer_id) >= id.seq;
}

}  // namespace

CausalOpLog::CausalOpLog(std::string_view genesis) : genesis_(input_sha256(genesis)) {}

std::string CausalOpLog::digest(const Operation& op) const {
    Writer w{"KROP1" + genesis_};
    w.operation(op);
    return input_sha256(w.bytes);
}

collab::Operation CausalOpLog::append(const std::string& peer, collab::Edit edit) {
    Operation op{{tick_ + 1, peer, sequence(clock_, peer) + 1},
                 {frontier_.begin(), frontier_.end()}, std::move(edit), {}};
    op.hash = digest(op);
    require(receive(op) == Receipt::Accepted);
    return op;
}

collab::Receipt CausalOpLog::integrate(const collab::Operation& op) {
    const auto& [tick, peer, seq] = op.op_id;
    if (seq <= sequence(clock_, peer)) return Receipt::Invalid;
    Clock context;
    Tick latest = 0;
    for (const auto& hash : op.parent_op_hashes) {
        const auto it = by_hash_.find(hash);
        if (it == by_hash_.end()) return Receipt::Buffered;
        join(context, it->second.clock);
        latest = std::max(latest, accepted_[it->second.index].op_id.lamport_tick);
    }
    if (tick != latest + 1 || seq != sequence(context, peer) + 1) return Receipt::Invalid;
    if (!clock_.contains(peer) && clock_.size() == max_peers) return Receipt::Full;
    if (const auto* undo = std::get_if<Undo>(&op.edit.change)) {
        const auto it = by_hash_.find(undo->target_hash);
        if (it == by_hash_.end() || retracted_.contains(undo->target_hash)) return Receipt::Invalid;
        const auto& target = accepted_[it->second.index];
        if (target.op_id.peer_id != peer || !observes(context, target.op_id) ||
            target.edit.entity != op.edit.entity || std::holds_alternative<Undo>(target.edit.change))
            return Receipt::Invalid;
        retracted_.insert(undo->target_hash);
    }
    context[peer] = seq;
    clock_[peer] = seq;
    tick_ = std::max(tick_, tick);
    for (const auto& hash : op.parent_op_hashes) frontier_.erase(hash);
    frontier_.insert(op.hash);
    by_hash_.emplace(op.hash, Entry{accepted_.size(), std::move(context)});
    accepted_.push_back(op);
    return Receipt::Accepted;
}

collab::Receipt CausalOpLog::receive(const collab::Operation& op) {
    const auto& parents = op.parent_op_hashes;
    if (!op.op_id.seq || op.op_id.seq > op.op_id.lamport_tick || parents.size() > max_peers ||
        (parents.empty() != (op.op_id.lamport_tick == 1)) ||
        !std::is_sorted(parents.begin(), parents.end()) ||
        std::adjacent_find(parents.begin(), parents.end()) != parents.end() ||
        !std::all_of(parents.begin(), parents.end(), is_hash))
        return Receipt::Invalid;
    try {
        if (op.hash != digest(op)) return Receipt::Invalid;
    } catch (const std::invalid_argument&) {
        return Receipt::Invalid;
    }
    if (by_hash_.contains(op.hash) || pending_.contains(op.hash)) return Receipt::Duplicate;
    const auto result = integrate(op);
    if (result == Receipt::Buffered) {
        if (pending_.size() == max_pending) return Receipt::Full;
        pending_.emplace(op.hash, op);
    }
    if (result != Receipt::Accepted) return result;

    // A buffered claim never reserves a peer sequence. Only a complete, verified
    // causal chain can consume it. Drain to a fixed point without recursion.
    bool progress;
    do {
        progress = false;
        for (auto it = pending_.begin(); it != pending_.end();) {
            const auto status = integrate(it->second);
            if (status == Receipt::Buffered) {
                ++it;
                continue;
            }
            if (status == Receipt::Accepted) progress = true;
            else ++rejected_;
            it = pending_.erase(it);
        }
    } while (progress && !pending_.empty());
    return result;
}

namespace {

// A capsule has one centre line, a via a zero-length line. A zone also
// includes the interior of its four edges. Use exact predicates even at tangency.
struct Copper {
    std::string_view net, layer;
    Point a, b;
    std::int64_t radius, clearance;
    bool rectangle;

    bool contains(Point p) const {
        return rectangle && a.x <= p.x && p.x <= b.x && a.y <= p.y && p.y <= b.y;
    }
    std::array<Point, 5> path() const {
        if (rectangle) return {a, Point{a.x, b.y}, b, Point{b.x, a.y}, a};
        return {a, b};
    }
};

std::optional<Copper> copper(const Change& change) {
    if (const auto* t = std::get_if<AddTrack>(&change))
        return Copper{t->net, t->layer, t->a, t->b, t->radius, t->clearance, false};
    if (const auto* v = std::get_if<AddVia>(&change))
        return Copper{v->net, {}, v->centre, v->centre, v->radius, v->clearance, false};
    if (const auto* z = std::get_if<EditZone>(&change))
        return Copper{z->net, z->layer, z->low, z->high, 0, z->clearance, true};
    return std::nullopt;
}

bool collision(const Copper& a, const Copper& b) {
    if (a.net == b.net || (!a.layer.empty() && !b.layer.empty() && a.layer != b.layer)) return false;
    if (a.contains(b.a) || b.contains(a.a)) return true;
    const auto limit = a.radius + b.radius + std::max(a.clearance, b.clearance);
    const auto close = [limit](Point p, Point q, Point c) {
        const auto contact = exact::contact(p, q, c, limit);
        return contact == exact::Contact::Inside || (limit == 0 && contact == exact::Contact::Tangent);
    };
    const auto x = a.path(), y = b.path();
    for (std::size_t i = 1; i <= (a.rectangle ? 4u : 1u); ++i) {
        for (std::size_t j = 1; j <= (b.rectangle ? 4u : 1u); ++j) {
            const Point p = x[i - 1], q = x[i], r = y[j - 1], s = y[j];
            if (exact::crossing(p, q, r, s) != exact::Crossing::Apart ||
                close(p, q, r) || close(p, q, s) || close(r, s, p) || close(r, s, q))
                return true;
        }
    }
    return false;
}

bool independent_properties(const Change& a, const Change& b) {
    const auto* x = std::get_if<UpdateNetProperty>(&a);
    const auto* y = std::get_if<UpdateNetProperty>(&b);
    return x && y && x->key != y->key;
}

bool same_field(const Change& a, const Change& b) {
    if (a.index() == b.index()) return !independent_properties(a, b);
    const auto geometry = [](const Change& c) {
        return std::holds_alternative<RemoveTrack>(c) || copper(c).has_value();
    };
    return geometry(a) && geometry(b);
}

}  // namespace

std::vector<collab::Conflict> CausalOpLog::concurrent_conflicts(std::size_t first) const {
    std::vector<Conflict> conflicts;
    for (auto i = first; i < accepted_.size(); ++i) {
        const auto& a = accepted_[i];
        if (std::holds_alternative<Undo>(a.edit.change)) continue;
        const auto& clock = by_hash_.at(a.hash).clock;
        for (std::size_t j = 0; j < i; ++j) {
            const auto& b = accepted_[j];
            // Integration is topological. Only the later arrival can observe the earlier one.
            if (observes(clock, b.op_id) || std::holds_alternative<Undo>(b.edit.change)) continue;
            if (a.edit.entity == b.edit.entity) {
                if (independent_properties(a.edit.change, b.edit.change)) continue;
            } else {
                const auto x = copper(a.edit.change), y = copper(b.edit.change);
                if (!x || !y || !collision(*x, *y)) continue;
            }
            const bool wins = a.op_id > b.op_id;
            conflicts.push_back({"CONCURRENT_CONFLICT_RECORD", wins ? a : b, wins ? b : a});
        }
    }
    return conflicts;
}

collab::BoardState CausalOpLog::replay(const std::set<std::string>& excluded) const {
    std::vector<const Operation*> order;
    for (const auto& op : accepted_) {
        if (!excluded.contains(op.hash) && !retracted_.contains(op.hash) && !std::holds_alternative<Undo>(op.edit.change))
            order.push_back(&op);
    }
    std::sort(order.begin(), order.end(), [](const Operation* a, const Operation* b) {
        return a->op_id > b->op_id;
    });

    BoardState state;
    std::map<std::string_view, std::vector<const Operation*>> versions;
    std::vector<std::pair<Copper, const Operation*>> routes;
    std::map<std::string, const Edit*> fields;
    for (const auto* op : order) {
        const auto& [entity, change] = op->edit;
        auto& current = versions[entity];
        // Resolve entity versions before testing geometry. Superseded tracks
        // and tombstones must never obstruct a route on a different net.
        const auto blocked = [&](const Operation* winner) {
            const bool concurrent = !observes(by_hash_.at(winner->hash).clock, op->op_id);
            if (winner->edit.entity == entity) {
                if (!concurrent) return same_field(change, winner->edit.change);
                if (independent_properties(change, winner->edit.change)) return false;
            }
            state.conflicts.push_back({concurrent ? "CONCURRENT_CONFLICT_RECORD" : "CLEARANCE_CONFLICT_RECORD",
                                       *winner, *op});
            return true;
        };
        if (std::any_of(current.begin(), current.end(), blocked)) continue;
        if (const auto shape = copper(change)) {
            const auto hit = std::find_if(routes.begin(), routes.end(), [&](const auto& route) {
                return collision(*shape, route.first);
            });
            if (hit != routes.end()) {
                blocked(hit->second);
                continue;
            }
            routes.emplace_back(*shape, op);
        }
        current.push_back(op);
        if (std::holds_alternative<RemoveTrack>(change)) continue;
        Writer w;
        w.edit(op->edit);
        fields.emplace(std::move(w.bytes), &op->edit);
    }

    // Hash layout content only. Peer names, arrival order, advisory state and
    // superseded writes do not change the identity of an otherwise equal board.
    std::string canonical = "KRBOARD1" + genesis_;
    for (const auto& [bytes, edit] : fields) {
        canonical += bytes;
        state.edits.push_back(*edit);
    }
    state.sha256 = input_sha256(canonical);
    return state;
}

collab::LeaseGrant RegionLeaseManager::acquire(const collab::RegionLease& request) {
    const auto& [peer, box, group, layer, ttl] = request;
    constexpr auto maximum = std::numeric_limits<Tick>::max();
    require(!peer.empty() && (box || !group.empty()) && ttl && ttl <= maximum - now_ && last_id_ < maximum);
    if (box) {
        const auto& [l, t, r, b] = *box;
        require(std::isfinite(l) && std::isfinite(t) && std::isfinite(r) && std::isfinite(b) &&
                l <= r && t <= b);
    }
    LeaseGrant grant{++last_id_, {}};
    for (const auto& entry : active_) {
        const auto& other = entry.second.request;
        if (peer == other.peer_id || (!layer.empty() && !other.layer.empty() && layer != other.layer))
            continue;
        const auto& area = other.region_bbox_mm;
        if ((!group.empty() && group == other.group) ||
            (box && area && box->left <= area->right && box->right >= area->left &&
             box->top <= area->bottom && box->bottom >= area->top))
            grant.overlapping_peers.insert(other.peer_id);
    }
    active_.emplace(grant.id, Lease{request, now_ + ttl});
    return grant;
}

bool RegionLeaseManager::release(const std::string& peer_id, collab::Tick id) {
    const auto it = active_.find(id);
    if (it == active_.end() || it->second.request.peer_id != peer_id) return false;
    active_.erase(it);
    return true;
}

void RegionLeaseManager::advance(collab::Tick now) {
    require(now >= now_);
    now_ = now;
    std::erase_if(active_, [now](const auto& entry) { return entry.second.expires <= now; });
}

namespace {

std::string frame(const Writer& payload) {
    Writer header;
    const auto size = payload.bytes.size() + hash_size;
    require(size + 8 <= CollabSessionEngine::max_frame_bytes);
    header.number(size);
    return header.bytes + payload.bytes + input_sha256(payload.bytes);
}

Reader open_frame(std::string_view bytes, const std::string& prefix) {
    Reader r{bytes};
    const auto size = r.count(CollabSessionEngine::max_frame_bytes - 8);
    require(size == r.bytes.size() && size >= hash_size);
    Reader payload{r.take(size - hash_size)};
    require(input_sha256(payload.bytes) == r.bytes && payload.take(prefix.size()) == prefix);
    return payload;
}

std::string delta_frame(const std::string& genesis, const std::vector<const Operation*>& ops) {
    Writer w{"KRDL1" + genesis};
    w.number(ops.size());
    for (const auto* op : ops) {
        w.operation(*op);
        w.text(op->hash);
    }
    return frame(w);
}

std::size_t apply_frame(CausalOpLog& log, Reader r) {
    const auto count = r.count(CollabSessionEngine::max_delta_ops);
    for (std::size_t i = 0; i < count; ++i) {
        const auto receipt = log.receive(r.operation());
        require(receipt != Receipt::Invalid && receipt != Receipt::Full);
    }
    require(r.bytes.empty());
    return count;
}

}  // namespace

CollabSessionEngine::CollabSessionEngine(std::string peer_id, std::string_view genesis)
    : peer_id_(std::move(peer_id)), log_(genesis) {
    require(!peer_id_.empty() && peer_id_.size() <= max_text);
}

collab::Operation CollabSessionEngine::edit(collab::Edit edit) {
    return log_.append(peer_id_, std::move(edit));
}

collab::Operation CollabSessionEngine::undo(const std::string& own_hash) {
    const auto it = log_.by_hash_.find(own_hash);
    require(it != log_.by_hash_.end());
    return edit({log_.accepted_[it->second.index].edit.entity, Undo{own_hash}});
}

std::string CollabSessionEngine::sync_offer(collab::Point cursor) const {
    Writer w{"KROF1" + log_.genesis_};
    w.id(peer_id_);
    w.point(cursor);
    w.number(log_.frontier_.size());
    for (const auto& hash : log_.frontier_) w.text(hash);
    // Unknown heads can hide a common prefix. Include the vector so even a
    // single-operation page can advance after both sides worked offline.
    w.number(log_.clock_.size());
    for (const auto& [peer, seq] : log_.clock_) {
        w.id(peer);
        w.number(seq);
    }
    return frame(w);
}

std::string CollabSessionEngine::sync_delta(std::string_view offer, std::size_t limit) {
    require(limit && limit <= max_delta_ops);
    auto r = open_frame(offer, "KROF1" + log_.genesis_);
    const auto from = r.text();
    require(!from.empty() && (peers_.contains(from) || peers_.size() < CausalOpLog::max_peers));
    const auto position = r.point();
    Clock known;
    const auto heads = r.count(CausalOpLog::max_peers);
    for (std::size_t i = 0; i < heads; ++i) {
        const auto hash = r.text();
        require(is_hash(hash));
        const auto it = log_.by_hash_.find(hash);
        if (it != log_.by_hash_.end()) join(known, it->second.clock);
    }
    const auto size = r.count(CausalOpLog::max_peers);
    for (std::size_t i = 0; i < size; ++i) {
        const auto peer = r.text();
        const auto seq = r.number();
        require(!peer.empty() && seq);
        known[peer] = std::max(known[peer], seq);
    }
    require(r.bytes.empty());
    peers_[from] = {position, now_};
    std::vector<const Operation*> page;
    for (const auto& op : log_.accepted_) {
        if (!observes(known, op.op_id)) page.push_back(&op);
        if (page.size() == limit) break;
    }
    return delta_frame(log_.genesis_, page);
}

std::size_t CollabSessionEngine::receive_delta(std::string_view delta) {
    auto r = open_frame(delta, "KRDL1" + log_.genesis_);
    // An empty sync response needs no snapshot of a potentially large log.
    if (r.bytes.size() == sizeof(Tick)) {
        require(r.number() == 0);
        return 0;
    }
    auto staged = log_;
    const auto count = apply_frame(staged, r);
    log_ = std::move(staged);
    return count;
}

void CollabSessionEngine::advance(collab::Tick now) {
    require(now >= now_);
    now_ = now;
}

std::optional<collab::Point> CollabSessionEngine::cursor(const std::string& peer) const {
    const auto it = peers_.find(peer);
    if (it == peers_.end()) return std::nullopt;
    return it->second.cursor;
}

bool CollabSessionEngine::partitioned(const std::string& peer, collab::Tick timeout) const {
    const auto it = peers_.find(peer);
    return it != peers_.end() && now_ - it->second.seen >= timeout;
}

std::size_t CollabSessionEngine::checkpoint(std::ostream& out, std::size_t since) const {
    const auto& ops = log_.operations();
    require(since <= ops.size());
    while (since < ops.size()) {
        std::vector<const Operation*> page;
        while (since < ops.size() && page.size() < max_delta_ops) page.push_back(&ops[since++]);
        const auto bytes = delta_frame(log_.genesis_, page);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    if (!out.flush()) throw std::ios_base::failure("cannot append collaboration log");
    return since;
}

void CollabSessionEngine::recover(std::istream& in) {
    require(log_.operations().empty() && !log_.pending());
    auto staged = log_;
    while (in.peek() != std::char_traits<char>::eof()) {
        std::string bytes(8, '\0');
        require(static_cast<bool>(in.read(bytes.data(), 8)));
        const auto n = Reader{bytes}.count(max_frame_bytes - 8);
        bytes.resize(n + 8);
        require(static_cast<bool>(in.read(bytes.data() + 8, static_cast<std::streamsize>(n))));
        const auto before = staged.operations().size();
        const auto count = apply_frame(staged, open_frame(bytes, "KRDL1" + staged.genesis_));
        require(count && !staged.pending() && staged.operations().size() == before + count);
    }
    require(in.eof() && !in.bad());
    log_ = std::move(staged);
}

}  // namespace kr
