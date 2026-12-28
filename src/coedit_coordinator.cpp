// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/coedit_coordinator.hpp"

#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <locale>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::coedit {
namespace {
namespace fs = std::filesystem;

bool valid(const Actor& actor) {
    return !actor.actor_id.empty() && actor.role >= Role::Human && actor.role <= Role::Assistant;
}

bool valid(const Region& r) { return r.left <= r.right && r.top <= r.bottom; }

bool valid(const Transaction& tx) {
    return valid(tx.actor) && !tx.batch_id.empty() && !tx.items.empty() && !tx.items.contains("") &&
           (!tx.region || valid(*tx.region)) && (!tx.settings || !tx.settings->empty());
}

std::set<std::string> keys(const Patch& items) {
    std::set<std::string> ids;
    for (const auto& [id, value] : items) ids.insert(id);
    return ids;
}

struct Footprint {
    Actor actor;
    Seq seq;
    std::set<std::string> ids;
    std::optional<Region> region;
    std::uint64_t lease_id = 0;
};

std::optional<Conflict> overlap(const Footprint& holder, const Footprint& request) {
    Conflict c{holder.actor, holder.seq, {}, {}, holder.lease_id};
    for (const auto& id : request.ids)
        if (holder.ids.contains(id)) c.shared_uuids.insert(id);
    if (holder.region && request.region) {
        const auto& a = *holder.region;
        const auto& b = *request.region;
        Region common{std::max(a.left, b.left), std::max(a.top, b.top),
                      std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
        if (valid(common)) c.intersection = common;
    }
    if (!c.intersection && c.shared_uuids.empty()) return {};
    return c;
}

struct Lease {
    Footprint area;
    Clock::time_point expires;
};

enum class Action { edit, undo, redo };
struct Record {
    Transaction tx;
    Action action;
    Outcome outcome;
    Patch inverse = {};
};

struct History {
    std::vector<Seq> undo, redo;
};

struct State {
    Items items;
    std::vector<Record> log;
    std::map<Actor, History> histories;
    std::map<std::string, Seq> tokens;
    std::optional<Transaction> pending;

    Seq seq() const { return log.size(); }

    // Undo and redo are new transactions. Each stack names the record to invert.
    void apply(Record record) {
        const auto& tx = record.tx;
        auto& h = histories[tx.actor];
        const Seq next = seq() + 1;
        if (record.action == Action::undo) {
            h.undo.pop_back();
            h.redo.push_back(next);
        } else {
            if (record.action == Action::redo) h.redo.pop_back();
            else h.redo.clear();
            h.undo.push_back(next);
        }
        for (const auto& [id, value] : tx.items) {
            auto& before = record.inverse[id];
            if (auto it = items.find(id); it != items.end()) before = it->second;
            if (value) items[id] = *value;
            else items.erase(id);
        }
        tokens.emplace(tx.batch_id, next);
        log.push_back(std::move(record));
    }
};

Result receipt(Seq seq, Outcome outcome, bool replay = false) {
    const auto status = outcome == Outcome::committed ? Status::ok : Status::partial;
    return {status, seq, {}, 0, replay, outcome};
}

// One versioned, checksummed stream. Quote strings so item bytes can include line
// breaks, quotes and NULs. A pending record is always last and never advances seq.
void write_record(std::ostream& out, const Transaction& tx, Action action, Outcome outcome) {
    out << int(action) << ' ' << int(outcome) << ' ' << std::quoted(tx.batch_id) << ' '
        << std::quoted(tx.actor.actor_id) << ' ' << int(tx.actor.role) << ' ' << tx.base_seq << ' '
        << tx.region.has_value();
    if (tx.region) {
        const auto& r = *tx.region;
        out << ' ' << r.left << ' ' << r.top << ' ' << r.right << ' ' << r.bottom;
    }
    out << ' ' << std::quoted(tx.settings.value_or("")) << ' ' << tx.refill << ' ' << tx.items.size();
    for (const auto& [id, value] : tx.items)
        out << ' ' << std::quoted(id) << ' ' << value.has_value() << ' ' << std::quoted(value.value_or(""));
    out << '\n';
}

void require_journal(bool condition) {
    if (!condition) throw std::runtime_error("Invalid coedit journal or workspace identity.");
}

void restore(State& state, const std::string& header, const std::string& bytes) {
    require_journal(bytes.starts_with(header) && bytes.size() >= header.size() + 64);
    const auto body = bytes.substr(0, bytes.size() - 64);
    require_journal(input_sha256(body) == bytes.substr(body.size()));
    std::istringstream in(body.substr(header.size()));
    in.imbue(std::locale::classic());
    while (in.peek() != std::char_traits<char>::eof()) {
        Transaction tx{};
        int action, outcome, role;
        bool region;
        require_journal(bool(in >> action >> outcome >> std::quoted(tx.batch_id) >>
                             std::quoted(tx.actor.actor_id) >> role >> tx.base_seq >> region));
        tx.actor.role = Role(role);
        if (region) {
            auto& r = tx.region.emplace();
            in >> r.left >> r.top >> r.right >> r.bottom;
        }
        std::string settings;
        std::size_t count;
        require_journal(bool(in >> std::quoted(settings) >> tx.refill >> count));
        if (!settings.empty()) tx.settings = settings;
        for (std::size_t i = 0; i < count; ++i) {
            std::string id, value;
            bool present;
            require_journal(bool(in >> std::quoted(id) >> present >> std::quoted(value)));
            if (present) tx.items[id] = value;
            else tx.items[id] = std::nullopt;
        }
        require_journal(in.get() == '\n' && !state.pending && valid(tx) && tx.items.size() == count &&
                        tx.base_seq <= state.seq() && !state.tokens.contains(tx.batch_id) &&
                        action >= 0 && action <= int(Action::redo) && outcome >= 0 &&
                        outcome <= int(Outcome::refill_failed) && Outcome(outcome) != Outcome::rolled_back);
        if (Outcome(outcome) == Outcome::unknown_outcome) {
            state.pending = std::move(tx);
        } else {
            const auto& h = state.histories[tx.actor];
            require_journal((Action(action) != Action::undo || !h.undo.empty()) &&
                            (Action(action) != Action::redo || !h.redo.empty()));
            state.apply({std::move(tx), Action(action), Outcome(outcome)});
        }
    }
}

std::string read_journal(const fs::path& path) {
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return {};
    require_journal(fs::is_regular_file(status));
    std::ifstream file(path, std::ios::binary);
    std::string bytes(fs::file_size(path), '\0');
    require_journal(!bytes.empty() && bool(file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) &&
                    file.peek() == std::char_traits<char>::eof() && !file.bad());
    return bytes;
}

Checkout checkout(const fs::path& root) {
    if (!fs::is_directory(root)) throw std::invalid_argument("Invalid coedit workspace.");
    const auto marker = fs::symlink_status(root / ".git");
    if (!fs::exists(marker)) return Checkout::unspecified;
    if (fs::is_regular_file(marker)) return Checkout::worktree;
    if (fs::is_directory(marker)) return Checkout::main;
    throw std::runtime_error("Invalid Git checkout marker.");
}
}  // namespace

struct Coordinator::Impl {
    const fs::path root;
    const Checkout kind;
    const fs::path journal;
    Now now;
    std::mutex mutex;
    std::vector<Lease> leases;
    std::uint64_t next_lease = 1;
    std::map<Actor, std::vector<Conflict>> notices;
    State state;
    std::string header, saved;

    Impl(const fs::path& path, Items initial, Now clock)
        : root(fs::canonical(path)), kind(checkout(root)), journal(root / ".hyperroute-coedit"),
          now(std::move(clock)) {
        if (initial.contains("") || !now)
            throw std::invalid_argument("Invalid coedit workspace.");
        std::ostringstream identity;
        identity.exceptions(std::ios::badbit | std::ios::failbit);
        identity.imbue(std::locale::classic());
        identity << std::quoted(root.generic_string()) << ' ' << int(kind);
        for (const auto& [id, value] : initial) identity << ' ' << std::quoted(id) << ' ' << std::quoted(value);
        header = "KR-COEDIT-1 " + input_sha256(identity.str()) + "\n";
        state.items = std::move(initial);
        saved = read_journal(journal);
        if (!saved.empty()) restore(state, header, saved);
    }

    bool matches(const Target& target) const {
        std::error_code ec;
        return target.confirmation == kind && fs::canonical(target.root, ec) == root && !ec &&
               checkout(root) == kind && !fs::is_symlink(fs::symlink_status(journal));
    }

    // Publish the staged state only after the atomic rename. If directory sync
    // failed after replacement, retain the visible state and report the I/O error.
    bool publish(const Target& target, State next) {
        std::ostringstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.imbue(std::locale::classic());
        out << header;
        for (const auto& r : next.log) write_record(out, r.tx, r.action, r.outcome);
        if (next.pending) write_record(out, *next.pending, Action::edit, Outcome::unknown_outcome);
        auto bytes = std::move(out).str();
        bytes += input_sha256(bytes);
        static std::mutex writers;
        std::lock_guard lock(writers);
        if (!matches(target)) return false;
        if (read_journal(journal) != saved) throw std::runtime_error("The coedit journal changed. Reopen it.");
        std::string error;
        bool replaced = false;
        const bool ok = write_file_atomic(journal, bytes, &error, &replaced);
        if (replaced) {
            saved = std::move(bytes);
            state = std::move(next);
        }
        if (!ok) throw std::runtime_error(error);
        return true;
    }

    Clock::time_point expire() {
        const auto time = now();
        std::erase_if(leases, [&](const Lease& lease) { return lease.expires <= time; });
        return time;
    }

    Result claim(Footprint request, Clock::duration ttl, bool active) {
        const auto time = expire();
        if (!valid(request.actor) || (active && request.actor.role != Role::Human) ||
            ttl <= Clock::duration::zero() || ttl > max_ttl || time > Clock::time_point::max() - ttl ||
            (request.region ? !valid(*request.region) : request.ids.empty() || request.ids.contains("")))
            return {Status::invalid, state.seq()};
        Result result{Status::ok, state.seq()};
        // A dispatched IPC write can already be visible at the host. A drag
        // cannot revoke that write or reserve its items until reconciliation.
        if (state.pending) {
            const auto& tx = *state.pending;
            if (auto c = overlap({tx.actor, state.seq(), keys(tx.items), tx.region}, request))
                return {Status::unknown_outcome, state.seq(), {*c}};
        }
        std::map<std::uint64_t, Conflict> displaced;
        for (const auto& lease : leases) {
            const auto& area = lease.area;
            if (area.actor == request.actor) continue;
            if (auto c = overlap(area, request)) {
                if (active && area.actor.role != Role::Human) displaced.emplace(area.lease_id, *c);
                else result.conflicts.push_back(*c);
            }
        }
        // A refusal must not evict tools in the other part of the envelope.
        if (!result.conflicts.empty()) return {Status::conflict, state.seq(), result.conflicts};
        std::erase_if(leases, [&](const Lease& lease) {
            auto it = displaced.find(lease.area.lease_id);
            if (it == displaced.end()) return false;
            auto notice = it->second;
            notice.blocking_actor = request.actor;
            notice.blocking_seq = state.seq();
            notices[lease.area.actor].push_back(std::move(notice));
            return true;
        });
        result.lease_id = request.lease_id = next_lease++;
        leases.push_back({std::move(request), time + ttl});
        return result;
    }

    Result submit(const Target& target, Transaction tx, Action action, bool ipc) {
        const auto seq = state.seq();
        if (!matches(target)) return {Status::wrong_checkout, seq};
        if (!valid(tx.actor) || tx.batch_id.empty() || tx.base_seq > seq ||
            (action == Action::edit && !valid(tx)) || (!ipc && (tx.settings || tx.refill)))
            return {Status::invalid, seq};
        if (auto it = state.tokens.find(tx.batch_id); it != state.tokens.end()) {
            const auto& old = state.log[it->second - 1];
            if (old.action != action || old.tx.actor != tx.actor || (action == Action::edit && old.tx != tx))
                return {Status::batch_id_reused, seq};
            return receipt(it->second, old.outcome, true);
        }
        if (state.pending) {
            if (state.pending->batch_id == tx.batch_id && (action != Action::edit || *state.pending != tx))
                return {Status::batch_id_reused, seq};
            return {Status::unknown_outcome, seq};
        }
        if (auto it = notices.find(tx.actor); it != notices.end())
            return {Status::preempted, seq, it->second};

        Seq since = tx.base_seq;
        if (action != Action::edit) {
            const auto it = state.histories.find(tx.actor);
            if (it == state.histories.end()) return {Status::empty_history, seq};
            const auto& stack = action == Action::undo ? it->second.undo : it->second.redo;
            if (stack.empty()) return {Status::empty_history, seq};
            since = stack.back();
            const auto& group = state.log[since - 1];
            tx.items = group.inverse;
            tx.region = group.tx.region;
        }

        const Footprint request{tx.actor, seq, keys(tx.items), tx.region};
        std::vector<Conflict> conflicts;
        for (Seq index = since; index < seq; ++index) {
            const auto& record = state.log[index];
            const auto& edit = record.tx;
            if (action != Action::edit && edit.actor == tx.actor) continue;
            auto c = overlap({edit.actor, index + 1, keys(edit.items), edit.region}, request);
            if (tx.settings && edit.settings && record.outcome != Outcome::settings_failed) {
                if (!c) c = Conflict{edit.actor, index + 1, {}, {}};
                c->shared_settings = true;
            }
            if (c) conflicts.push_back(*c);
        }
        if (!conflicts.empty())
            return {action == Action::edit ? Status::conflict : Status::dependency, seq, conflicts};

        expire();
        for (const auto& lease : leases) {
            if (lease.area.actor == tx.actor) continue;
            if (auto c = overlap(lease.area, request)) conflicts.push_back(*c);
        }
        if (!conflicts.empty()) return {Status::conflict, seq, conflicts};
        for (const auto& [id, value] : tx.items)
            if (!value && !state.items.contains(id)) return {Status::invalid, seq};

        // Apply only the patch to today's state. Keep the original base for token checks.
        auto next = state;
        if (ipc) next.pending = std::move(tx);
        else next.apply({std::move(tx), action, Outcome::committed});
        if (!publish(target, std::move(next))) return {Status::wrong_checkout, seq};
        return ipc ? Result{Status::prepared, seq} : receipt(seq + 1, Outcome::committed);
    }
};

Coordinator::Coordinator(const fs::path& root, Items initial, Now now)
    : impl_(std::make_unique<Impl>(root, std::move(initial), std::move(now))) {}
Coordinator::~Coordinator() = default;

Seq Coordinator::current_seq() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state.seq();
}

Snapshot Coordinator::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    return {impl_->state.seq(), impl_->state.items};
}

Result Coordinator::claim_region(const Actor& actor, Region region, Clock::duration ttl, bool active) {
    std::lock_guard lock(impl_->mutex);
    return impl_->claim({actor, impl_->state.seq(), {}, region}, ttl, active);
}

Result Coordinator::claim_items(const Actor& actor, std::set<std::string> ids, Clock::duration ttl, bool active) {
    std::lock_guard lock(impl_->mutex);
    return impl_->claim({actor, impl_->state.seq(), std::move(ids), {}}, ttl, active);
}

Result Coordinator::release(const Actor& actor, std::uint64_t id) {
    std::lock_guard lock(impl_->mutex);
    impl_->expire();
    auto count = std::erase_if(impl_->leases, [&](const Lease& lease) {
        return lease.area.lease_id == id && lease.area.actor == actor;
    });
    return {count ? Status::ok : Status::invalid, impl_->state.seq()};
}

std::vector<Conflict> Coordinator::take_preemptions(const Actor& actor) {
    std::lock_guard lock(impl_->mutex);
    auto node = impl_->notices.extract(actor);
    if (node.empty()) return {};
    return std::move(node.mapped());
}

Result Coordinator::commit(const Target& target, const Transaction& tx) {
    std::lock_guard lock(impl_->mutex);
    return impl_->submit(target, tx, Action::edit, false);
}

Result Coordinator::undo(const Target& target, const Actor& actor, const std::string& id) {
    std::lock_guard lock(impl_->mutex);
    return impl_->submit(target, {id, actor, impl_->state.seq(), {}}, Action::undo, false);
}

Result Coordinator::redo(const Target& target, const Actor& actor, const std::string& id) {
    std::lock_guard lock(impl_->mutex);
    return impl_->submit(target, {id, actor, impl_->state.seq(), {}}, Action::redo, false);
}

Result Coordinator::prepare(const Target& target, const Transaction& tx) {
    std::lock_guard lock(impl_->mutex);
    return impl_->submit(target, tx, Action::edit, true);
}

std::optional<Transaction> Coordinator::pending() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state.pending;
}

Result Coordinator::finish(const Target& target, const std::string& id, Outcome outcome) {
    std::lock_guard lock(impl_->mutex);
    const auto& state = impl_->state;
    const auto seq = state.seq();
    if (!impl_->matches(target)) return {Status::wrong_checkout, seq};
    if (auto it = state.tokens.find(id); it != state.tokens.end())
        return receipt(it->second, state.log[it->second - 1].outcome, true);
    if (!state.pending || state.pending->batch_id != id || outcome < Outcome::committed ||
        outcome > Outcome::refill_failed || (outcome == Outcome::settings_failed && !state.pending->settings) ||
        (outcome == Outcome::refill_failed && !state.pending->refill))
        return {Status::invalid, seq};
    if (outcome == Outcome::unknown_outcome) return {Status::unknown_outcome, seq};

    auto next = state;
    if (outcome != Outcome::rolled_back) next.apply({*state.pending, Action::edit, outcome});
    next.pending.reset();
    if (!impl_->publish(target, std::move(next))) return {Status::wrong_checkout, seq};
    if (outcome == Outcome::rolled_back) return {Status::rolled_back, seq, {}, 0, false, outcome};
    return receipt(seq + 1, outcome);
}

}  // namespace kr::coedit
