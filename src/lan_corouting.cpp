// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/lan_corouting.hpp"
#include "kr/gui_interactive_router.hpp"
#include "kr/input_sha256.hpp"
#include "lan_exchange.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <stdexcept>

namespace kr::lan {
namespace {
using concurrent::Exchange;
using concurrent::wire::Reader;
using concurrent::wire::Writer;
using namespace std::chrono_literals;

// Keep the full replay and all seats below the encrypted frame limit.
constexpr std::size_t max_entries = 256, max_seats = 16;

void check(bool valid) {
    if (!valid) throw std::invalid_argument("The co-routing request is invalid.");
}

bool label(const std::string& name) {
    return name.size() <= 128 && std::ranges::none_of(name, [](unsigned char c) { return c < 32; });
}

bool bounded(Point p) {
    constexpr auto limit = 10000000000LL;
    return p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit;
}

Vec2 um(Point p) { return {p.x / 1000., p.y / 1000.}; }

void write(Writer& w, const Route& route) {
    w.text(route.net);
    w.text(route.layer);
    w.points(route.path);
}

Route read_route(Reader& r) {
    Route route{r.text(), r.text(), r.points()};
    check(label(route.net) && label(route.layer) && route.path.size() <= 64 &&
          std::ranges::all_of(route.path, bounded));
    return route;
}

void write(Writer& w, const Lease& l) {
    w.text(l.net);
    w.text(l.component);
    w.text(l.sheet);
    w.text(l.net_class);
    if (l.region) w.points({l.region->first, l.region->second});
    else w.points({});
}

Lease read_lease(Reader& r) {
    Lease l{r.text(), r.text(), {}};
    l.sheet = r.text();
    l.net_class = r.text();
    check(label(l.sheet) && label(l.net_class));
    auto p = r.points();
    check(label(l.net) && label(l.component));
    if (!p.empty()) {
        check(p.size() == 2 && bounded(p[0]) && bounded(p[1]) && p[0].x < p[1].x && p[0].y < p[1].y);
        l.region = {p[0], p[1]};
    }
    return l;
}

concurrent::Locks locks(const Lease& l) {
    concurrent::Locks result;
    if (!l.net.empty()) result.nets.push_back(l.net);
    if (!l.component.empty()) result.components.push_back(l.component);
    if (l.region) {
        const auto [a, b] = *l.region;
        result.regions.push_back({a, {a.x, b.y}, b, {b.x, a.y}});
    }
    return result;
}

std::string genesis(const GuiDesign& design) {
    if (!design.sheets.empty()) return project_digest(design);
    Writer w;
    w.text(input_sha256(design.board));
    for (const auto* part : {&design.project, &design.rules})
        w.text(*part ? input_sha256(**part) : "");
    return input_sha256(w.data);
}

void write(Writer& w, const ProjectEdit& edit) {
    w.number(static_cast<unsigned>(edit.kind));
    w.text(edit.scope);
    w.text(edit.target);
    w.text(edit.value);
    w.number(edit.microns);
    w.points({edit.position});
}

ProjectEdit read_change(Reader& r) {
    ProjectEdit edit{static_cast<Change>(r.count(static_cast<unsigned>(Change::Place))),
                     r.text(), r.text(), r.text(), r.number()};
    const auto position = r.points();
    check(label(edit.scope) && label(edit.target) && label(edit.value) &&
          position.size() == 1 && bounded(position.front()));
    edit.position = position.front();
    return edit;
}

void write(Writer& w, const Entry& e) {
    w.number(e.revision);
    w.text(e.actor);
    write(w, e.route);
    w.number(e.undo);
    w.text(e.sha256);
    w.number(e.change.has_value());
    if (e.change) write(w, *e.change);
    w.text(e.project_sha256);
}

struct Run {
    Route route;
    double width;
};

// Recover the complete edit from the board rules. A peer cannot specify
// the width, paste raw board data, move old copper or replace a zone.
struct Replica {
    GuiSnapshot initial;
    int threads;
    zone::IncrementalCopperHealer healer;
    View view;
    std::map<Revision, Run> active;
    std::vector<std::string> chain;

    Replica(GuiSnapshot start, int workers)
        : initial(start), threads(std::clamp(workers, 1, 32)), healer(threads) {
        check(initial.design && !initial.design->board.empty());
        view.project = initial.design;
        view.project_sha256 = project_digest(*initial.design);
        view.board = initial.design->board;
        view.sha256 = input_sha256(view.board);
        view.log.reserve(max_entries);
        chain.reserve(max_entries + 1);
        chain.push_back(genesis(*initial.design));
    }

    void authorize(const Entry& e, const Run& run, const KiCadPcb& pcb) const {
        const auto& lease = view.seats.at(e.actor).lease;
        const auto& route = run.route;
        const auto radius = static_cast<std::int64_t>(std::ceil(run.width * 500));
        concurrent::LockTable others;
        for (const auto& [id, seat] : view.seats)
            if (id != e.actor) others.acquire(id, locks(seat.lease));
        if (lease.net != route.net) {
            check(lease.region.has_value());
            const auto [lo, hi] = *lease.region;
            for (auto p : route.path)
                check(p.x >= lo.x + radius && p.x <= hi.x - radius &&
                      p.y >= lo.y + radius && p.y <= hi.y - radius);
        }
        for (std::size_t i = 1; i < route.path.size(); ++i) {
            auto a = route.path[i - 1], b = route.path[i];
            check(others.permits(e.actor, {concurrent::Kind::Track, "track", route.layer, {},
                                           {route.net}, {a, b}, radius}));
            for (const auto& fp : pcb.footprints) {
                for (const auto& [id, seat] : view.seats) {
                    if (id == e.actor || seat.lease.component.empty() || seat.lease.component != fp.reference) continue;
                    for (const auto& pad : fp.pads)
                        if (pad.on_layer(route.layer))
                            check(dist_segment_shape(um(a), um(b), pad.copper_shape_world()) > run.width / 2);
                }
            }
        }
    }

    void append(Entry e, bool replay) {
        check(e.revision == view.revision() + 1 && e.revision <= max_entries);
        const bool unified = !initial.design->sheets.empty();
        check(unified || !e.change);
        auto base = unified ? std::make_shared<GuiDesign>(project_base(*initial.design, view, e, replay)) : nullptr;
        const GuiSnapshot source{initial.revision, unified ? base : initial.design};
        auto next = active;
        std::optional<GuiInteractiveRouter> verifier;
        const auto pcb = read_kicad_pcb(view.board, UnknownBoardToken::Preserve);
        if (e.change || (e.undo && unified && view.log.at(e.undo - 1).change)) {
            // The project candidate already contains this edit or its inverse.
        } else if (e.undo) {
            check(next.contains(e.undo) && view.log.at(e.undo - 1).actor == e.actor);
            const auto& run = next.at(e.undo);
            if (!replay) authorize(e, run, pcb);
            for (auto it = next.upper_bound(e.undo); it != next.end(); ++it)
                check(it->second.route.net != run.route.net);
            next.erase(e.undo);
        } else {
            const auto& r = e.route;
            check(!r.net.empty() && r.path.size() >= 2 &&
                  route_anchor(pcb, r.layer, um(r.path.front()), 0.0001, r.net).has_value());
            verifier.emplace(source, RouteAnchor{r.net, um(r.path.front())}, false, threads);
            Run run{r, verifier->dimensions(r.layer).width_um};
            if (!replay) authorize(e, run, pcb);
            for (std::size_t i = 1; i < r.path.size(); ++i) {
                const auto a = r.path[i - 1], b = r.path[i];
                check(a != b);
                for (std::size_t j = 1; j < i; ++j)
                    check(exact::crossing(a, b, r.path[j - 1], r.path[j]) != exact::Crossing::Overlap);
                for (const auto& s : pcb.segments)
                    if (s.layer == r.layer && s.net_name == r.net) {
                        auto nm = [](Vec2 p) -> Point { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; };
                        check(exact::crossing(a, b, nm(s.start_um), nm(s.end_um)) != exact::Crossing::Overlap);
                    }
            }
            next.emplace(e.revision, std::move(run));
        }

        // Sort by geometry before the fill and the file write. Keep the
        // host order only in the log. Undo uses the same initial bytes.
        std::vector<const Run*> ordered;
        for (const auto& [id, run] : next) ordered.push_back(&run);
        std::ranges::sort(ordered, {}, &Run::route);
        std::vector<KiCadSegment> tracks;
        for (auto* run : ordered) {
            const auto& r = run->route;
            for (std::size_t i = 1; i < r.path.size(); ++i) {
                auto& s = tracks.emplace_back();
                s.net_name = r.net;
                s.layer = r.layer;
                s.width_um = run->width;
                s.start_um = um(r.path[i - 1]);
                s.end_um = um(r.path[i]);
            }
        }
        if (!verifier && !ordered.empty()) {
            const auto& first = ordered.front()->route;
            verifier.emplace(source, RouteAnchor{first.net, um(first.path.front())}, false, threads);
        }
        auto board = verifier ? verifier->checked_tracks(std::move(tracks), healer) : source.design->board;
        if (unified) {
            base->board = board;
            check_regions(*base, threads);
            const auto digest = project_digest(*base);
            if (replay) check(e.project_sha256 == digest);
            if (e.undo && e.undo == view.revision())
                check(digest == (e.undo == 1 ? project_digest(*initial.design) : view.log[e.undo - 2].project_sha256));
            e.project_sha256 = digest;
        }
        auto hash = input_sha256(board);
        if (replay) check(hash == e.sha256);
        if (e.undo && e.undo == view.revision())
            check(hash == (e.undo == 1 ? input_sha256(initial.design->board) : view.log[e.undo - 2].sha256));
        e.sha256 = hash;
        Writer record{chain.back()};
        write(record, e);
        chain.push_back(input_sha256(record.data));
        if (unified) {
            view.project_sha256 = e.project_sha256;
            view.project = std::move(base);
        }
        view.log.push_back(std::move(e));
        view.board.swap(board);
        view.sha256.swap(hash);
        active.swap(next);
    }
};
}  // namespace

struct Host::State {
    struct Invite {
        std::string actor;
        Secret key;
        Clock::time_point expires;
    };
    std::mutex mutex;
    Replica replica;
    std::function<Clock::time_point()> now;
    std::map<std::string, Invite> invites;
    std::map<std::string, Clock::time_point> leases, presence;
    std::unique_ptr<Exchange> exchange;  // Join the worker before the other members go out of scope.

    State(GuiSnapshot initial, int threads, std::function<Clock::time_point()> clock)
        : replica(initial, threads), now(std::move(clock)) {}

    void expire() {
        const auto t = now();
        auto& seats = replica.view.seats;
        std::erase_if(invites, [&](const auto& item) {
            if (item.second.expires > t) return false;
            seats.erase(item.second.actor);
            leases.erase(item.second.actor);
            presence.erase(item.second.actor);
            return true;
        });
        for (auto& [actor, seat] : seats)
            if (!leases.contains(actor) || leases.at(actor) <= t) {
                seat.lease = {};
                leases.erase(actor);
            }
        std::erase_if(seats, [&](const auto& item) {
            return !leases.contains(item.first) && presence.at(item.first) <= t;
        });
    }

    std::string conflict;
    bool dispatch(const std::string& actor, Reader& r, std::uint64_t op, Revision start) {
        auto& view = replica.view;
        if (op == 'P') {
            auto p = r.points();
            auto selection = r.text();
            r.finish();
            check(p.size() == 1 && bounded(p.front()) && label(selection));
            view.seats.at(actor).cursor = p.front();
            view.seats.at(actor).selection = std::move(selection);
            return true;
        }
        if (op == 'L') {
            const auto ttl = r.count(300);
            auto lease = read_lease(r);
            r.finish();
            if (ttl) {
                for (const auto& [id, seat] : view.seats) {
                    if (id == actor) continue;
                    if ((!lease.sheet.empty() && seat.lease.sheet == lease.sheet) ||
                        (!lease.net_class.empty() && seat.lease.net_class == lease.net_class)) {
                        conflict = "Lock held by " + id;
                        return false;
                    }
                }
                concurrent::LockTable table;
                for (const auto& [id, seat] : view.seats)
                    if (id != actor) table.acquire(id, locks(seat.lease));
                const bool domain = !lease.sheet.empty() || !lease.net_class.empty();
                if (domain && (view.project->sheets.empty() ||
                               (!lease.sheet.empty() && !view.project->sheets.contains(lease.sheet)))) return false;
                if ((!domain || lease.region || !lease.net.empty() || !lease.component.empty()) &&
                    !table.acquire(actor, locks(lease))) return false;
                leases[actor] = now() + std::chrono::seconds(ttl);
            } else {
                lease = {};
                leases.erase(actor);
            }
            view.seats.at(actor).lease = std::move(lease);
            return true;
        }
        check(op == 'A' || op == 'U' || op == 'E');
        auto expected = r.number();
        Entry e{start + 1, actor, {}, 0, {}};
        if (op == 'A') e.route = read_route(r);
        else if (op == 'E') e.change = read_change(r);
        else {
            e.undo = r.number();
            check(e.undo > 0);
        }
        r.finish();
        if (start != view.revision() || expected != start) {
            conflict = describe(e) + " is stale. Check revision " + std::to_string(view.revision());
            for (auto i = std::min<Revision>(start, expected); i < view.revision(); ++i) {
                const auto& prior = view.log[i];
                if (conflict.size() > 3000) break;
                conflict += " | " + prior.actor + " " + describe(prior);
            }
            return false;
        }
        if (!leases.contains(actor)) {
            conflict = "Acquire a current lock.";
            return false;
        }
        try {
            replica.append(std::move(e), false);
            return true;
        } catch (const std::exception& error) {
            conflict = std::string(error.what()).substr(0, 1024);
            return false;
        }
    }

    std::string handle(const std::string& id, std::string_view message) {
        std::lock_guard guard(mutex);
        expire();
        const auto& actor = invites.at(id).actor;
        auto& view = replica.view;
        Reader r{message};
        const auto start = r.count(view.log.size());
        check(r.text() == replica.chain.at(start));
        auto op = r.number();
        presence[actor] = now() + 5s;
        view.seats.try_emplace(actor);
        Writer reply;
        conflict.clear();
        reply.number(dispatch(actor, r, op, start));
        reply.text(conflict);
        reply.number(view.revision() - start);
        for (auto i = start; i < view.log.size(); ++i) write(reply, view.log[i]);
        reply.text(replica.chain.back());
        reply.number(view.seats.size());
        for (const auto& [name, seat] : view.seats) {
            reply.text(name);
            reply.points({seat.cursor});
            reply.text(seat.selection);
            write(reply, seat.lease);
        }
        return reply.data;
    }
};

Host::Host(GuiSnapshot initial, int threads, std::function<Clock::time_point()> now)
    : state_(std::make_unique<State>(initial, threads, std::move(now))) {}
Host::~Host() = default;

Secret Host::invite(const std::string& actor, std::chrono::seconds lifetime) {
    auto& s = *state_;
    std::lock_guard guard(s.mutex);
    s.expire();
    check(label(actor) && !actor.empty() && lifetime > 0s && lifetime <= 24h && s.invites.size() < max_seats);
    for (const auto& [id, invite] : s.invites) check(invite.actor != actor);
    for (const auto& entry : s.replica.view.log) check(entry.actor != actor);
    const auto key = concurrent::random_secret();
    s.invites.emplace(Exchange::id(key), State::Invite{actor, key, s.now() + lifetime});
    return key;
}

std::uint16_t Host::listen(const std::string& address) {
    auto& s = *state_;
    check(!s.exchange);
    s.exchange = std::make_unique<Exchange>(address, [&s](const std::string& id) {
        std::lock_guard guard(s.mutex);
        s.expire();
        return s.invites.at(id).key;
    }, [&s](const std::string& id, std::string_view message) { return s.handle(id, message); });
    return s.exchange->port();
}

View Host::view() const {
    std::lock_guard guard(state_->mutex);
    state_->expire();
    return state_->replica.view;
}

struct Peer::State {
    Replica replica;
    Secret key;
    std::uint16_t port;
    std::string address;
    std::string applied, conflict;
    std::uint64_t local_revision;

    State(GuiSnapshot initial, Secret token, std::uint16_t number, std::string ip, int threads)
        : replica(initial, threads), key(token), port(number), address(std::move(ip)),
          applied(project_digest(*initial.design)), local_revision(initial.revision) {}

    bool request(char op, const Writer& payload) {
        auto& view = replica.view;
        Writer w;
        w.number(view.revision());
        w.text(replica.chain.back());
        w.number(static_cast<unsigned char>(op));
        const auto result = Exchange::request(address, port, key, w.data + payload.data);
        Reader r{result};
        const bool accepted = r.count(1) != 0;
        auto witness = r.text();
        auto missing = r.count(max_entries);
        // Do not expose a prefix of a failed replay.
        std::unique_ptr<Replica> trial;
        if (missing) {
            trial = std::make_unique<Replica>(replica.initial, replica.threads);
            trial->view = view;
            trial->chain = replica.chain;
            trial->active = replica.active;
            for (; missing; --missing) {
                Entry e{r.number(), r.text(), read_route(r), r.number(), r.text()};
                if (r.count(1)) e.change = read_change(r);
                e.project_sha256 = r.text();
                trial->append(std::move(e), true);
            }
        }
        check(r.text() == (trial ? trial->chain : replica.chain).back());
        std::map<std::string, Seat> seats;
        for (auto count = r.count(max_seats); count; --count) {
            auto actor = r.text();
            const auto cursor = r.points();
            check(cursor.size() == 1);
            seats.emplace(actor, Seat{cursor.front(), r.text(), read_lease(r)});
        }
        r.finish();
        if (trial) {
            view = std::move(trial->view);
            replica.chain.swap(trial->chain);
            replica.active.swap(trial->active);
        }
        conflict.swap(witness);
        view.seats.swap(seats);
        return accepted;
    }
};

Peer::Peer(GuiSnapshot initial, Secret key, std::uint16_t port, std::string address, int threads)
    : state_(std::make_unique<State>(initial, key, port, std::move(address), threads)) {}
Peer::~Peer() = default;
const View& Peer::view() const { return state_->replica.view; }

void Peer::sync(Point cursor, std::string selection) {
    Writer w;
    w.points({cursor});
    w.text(selection);
    check(state_->request('P', w));
}

bool Peer::acquire(const Lease& lease, std::chrono::seconds lifetime) {
    check(lifetime > 0s && lifetime <= 300s);
    Writer w;
    w.number(lifetime.count());
    write(w, lease);
    return state_->request('L', w);
}

void Peer::release() {
    Writer w;
    w.number(0);
    write(w, Lease{});
    check(state_->request('L', w));
}

bool Peer::submit(Revision if_revision, const Route& route) {
    Writer w;
    w.number(if_revision);
    write(w, route);
    return state_->request('A', w);
}

const std::string& Peer::conflict() const { return state_->conflict; }

bool Peer::edit(Revision if_revision, const ProjectEdit& edit) {
    Writer w;
    w.number(if_revision);
    write(w, edit);
    return state_->request('E', w);
}

bool Peer::undo(Revision if_revision, Revision target) {
    Writer w;
    w.number(if_revision);
    w.number(target);
    return state_->request('U', w);
}

bool Peer::apply(GuiDocument& document) {
    auto& s = *state_;
    const auto current = document.snapshot();
    check(!document.preview() && current.revision == s.local_revision && project_digest(*current.design) == s.applied);
    if (!current.design->sheets.empty()) {
        if (s.applied == view().project_sha256) return false;
        document.apply_project(*view().project, current.revision);
    } else {
        if (current.design->board == view().board) return false;
        document.apply_placement(read_kicad_pcb(view().board, UnknownBoardToken::Preserve), current.revision);
    }
    s.local_revision = document.revision();
    s.applied = project_digest(*document.snapshot().design);
    return true;
}
}  // namespace kr::lan
