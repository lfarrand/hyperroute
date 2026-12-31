// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/session_replay_gpu_backoff.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
std::string quote(std::string_view s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : s) {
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

std::string serialize(const SessionRoutes& routes) {
    std::string out = "{";
    for (const auto& [net, bytes] : routes) {
        if (out.size() > 1) out += ',';
        out += quote(net) + ":" + quote(bytes);
    }
    return out + "}\n";
}

std::string digest(const std::string& history, std::size_t head, const std::string& net,
                   const std::string& proposal) {
    return input_sha256(history + ":" + std::to_string(head) + ":" + quote(net) + ":" + quote(proposal));
}
} // namespace

TransactionalSession::TransactionalSession(SessionRouter router, unsigned threads, SessionRoutes initial)
    : router_(std::move(router)), threads_(threads) {
    if (!router_ || !threads_) throw std::invalid_argument("router and positive thread count required");
    auto hash = input_sha256(serialize(initial));
    history_.push_back(std::make_shared<const SessionRevision>(0, 0, std::move(initial), std::move(hash)));
}

std::string TransactionalSession::state_sha256() const {
    return digest(history_.back()->history_sha256, head_, pending_net_, pending_route_);
}

void TransactionalSession::route(const std::string& net) { apply("route", net); }

void TransactionalSession::commit() { apply("commit"); }

void TransactionalSession::rip_net(const std::string& net) { apply("rip_net", net); }

void TransactionalSession::undo() { apply("undo"); }

void TransactionalSession::restore(std::size_t id) { apply("restore", {}, id); }

std::string TransactionalSession::save() {
    auto bytes = serialize(revision()->routes);
    apply("save");
    return bytes;
}

std::string TransactionalSession::dry_run(const std::string& net) const {
    if (net.empty()) throw std::invalid_argument("empty net");
    return router_(revision()->routes, net, threads_);
}

void TransactionalSession::apply(std::string_view op, const std::string& arg, std::size_t id) {
    auto next = head_;
    RevisionHandle publish;
    std::string net, proposal, args = "{}";
    const auto current = revision();
    if (!pending_net_.empty() && op != "commit" && op != "undo")
        throw std::logic_error("commit or undo the staged route first");
    if (op == "route" || op == "rip_net") args = "{\"net\":" + quote(arg) + "}";
    if (op == "route") {
        net = arg;
        proposal = dry_run(net);
    } else if (op == "commit" || op == "rip_net") {
        auto routes = current->routes;
        if (op == "commit") {
            if (pending_net_.empty()) throw std::logic_error("nothing staged");
            routes[pending_net_] = pending_route_;
        } else if (!routes.erase(arg)) {
            throw std::invalid_argument("net not routed");
        }
        next = history_.size();
        // Bind all available checkpoints, including abandoned branches.
        auto hash = input_sha256(history_.back()->history_sha256 + ":" + std::to_string(head_) + ":" +
                                 serialize(routes));
        publish = std::make_shared<const SessionRevision>(next, head_, std::move(routes), std::move(hash));
    } else if (op == "undo") {
        if (pending_net_.empty()) {
            if (!head_) throw std::logic_error("no earlier revision");
            next = current->parent;
        }
    } else if (op == "restore") {
        next = history_.at(id)->id;
        args = "{\"rev_id\":" + std::to_string(id) + "}";
    } else if (op != "save") {
        throw std::invalid_argument("unknown operation");
    }
    const auto post = digest((publish ? publish : history_.back())->history_sha256, next, net, proposal);
    const auto entry = "{\"op\":" + quote(op) + ",\"args\":" + args + ",\"pre_sha256\":\"" + state_sha256() +
                       "\",\"post_sha256\":\"" + post + "\"}\n";
    // Finish throwing work before publishing the new head or proposal.
    if (publish && history_.size() == history_.capacity()) history_.reserve(history_.size() * 2);
    log_ += entry;
    if (publish) history_.push_back(std::move(publish));
    head_ = next;
    pending_net_.swap(net);
    pending_route_.swap(proposal);
}

TransactionalSession replay_session_log(std::string_view jsonl, SessionRouter router, unsigned threads,
                                        SessionRoutes initial) {
    TransactionalSession session(std::move(router), threads, std::move(initial));
    for (std::size_t step = 1; !jsonl.empty(); ++step) {
        try {
            auto line = jsonl.substr(0, jsonl.find('\n'));
            detail::JsonValue row;
            std::string error;
            if (!detail::StrictJsonParser(line).parse(row, error)) throw std::invalid_argument(error);
            const auto& obj = row.obj_val;
            if (obj.at("pre_sha256").str_val != session.state_sha256())
                throw std::runtime_error("pre_sha256 mismatch");
            const auto& op = obj.at("op").str_val;
            const auto& args = obj.at("args").obj_val;
            auto before = session.log_.size();
            if (op == "route" || op == "rip_net")
                session.apply(op, args.at("net").str_val);
            else if (op == "restore")
                session.restore(static_cast<std::size_t>(args.at("rev_id").int_val));
            else
                session.apply(op);
            if (obj.at("post_sha256").str_val != session.state_sha256())
                throw std::runtime_error("post_sha256 mismatch");
            if (std::string_view(session.log_).substr(before, line.size()) != line ||
                session.log_.size() - before != line.size() + 1)
                throw std::runtime_error("noncanonical entry");
            jsonl.remove_prefix(std::min(jsonl.size(), line.size() + 1));
        } catch (const std::exception& e) {
            throw std::runtime_error("session step " + std::to_string(step) + ": " + e.what());
        }
    }
    return session;
}

namespace gpu {
std::string BackoffTelemetry::json() const {
    return "{\"gpu_refusals\":" + std::to_string(gpu_refusals) +
           ",\"gpu_backoff_skips\":" + std::to_string(gpu_backoff_skips) +
           ",\"cpu_fallbacks\":" + std::to_string(cpu_fallbacks) + "}";
}

DeviceBackoff::DeviceBackoff(std::function<Clock::time_point()> now) : now_(std::move(now)) {}

void DeviceBackoff::refuse(Clock::time_point now) {
    delay_ = delay_.count() ? std::min(Seconds(900), 2 * delay_) : Seconds(30);
    until_ = now + delay_;
    ++counts_.gpu_refusals;
    ++counts_.cpu_fallbacks;
}

AdmissionDecision DeviceBackoff::admit(std::uint64_t free, std::uint64_t required, std::uint64_t margin) {
    std::lock_guard guard(lock_);
    auto now = now_();
    if (delay_.count() && now < until_) {
        ++counts_.gpu_backoff_skips;
        ++counts_.cpu_fallbacks;
        return AdmissionDecision::SkipBackoffCpuFallback;
    }
    if (free < required || free - required < margin) {
        refuse(now);
        return AdmissionDecision::RefuseInsufficientVramCpuFallback;
    }
    return AdmissionDecision::AdmitGpu;
}

void DeviceBackoff::allocation_result(bool accepted) {
    std::lock_guard guard(lock_);
    if (accepted)
        delay_ = Seconds(0);
    else
        refuse(now_());
}

DeviceBackoff::Seconds DeviceBackoff::cooldown() const {
    std::lock_guard guard(lock_);
    return delay_;
}

BackoffTelemetry DeviceBackoff::telemetry() const {
    std::lock_guard guard(lock_);
    return counts_;
}
} // namespace gpu
} // namespace kr
