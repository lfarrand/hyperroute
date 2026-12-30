// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_trust_persistence.hpp"
#include "kr/checkpoint.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>
#include <utility>

namespace kr::gui_ai_trust {
namespace {

bool digest_ok(std::string_view s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}

using Interval = std::pair<std::int32_t, std::int32_t>;
struct Edge {
    Interval span;
    bool add;
};
using Events = std::map<std::int32_t, std::vector<Edge>>;

// Sweep both snapshots together. Count moved copper at both positions,
// overlap only once, including coincident tiles on different layers.
double union_area(const Events& events) {
    std::multiset<Interval> live;
    std::int64_t last_x = 0;
    std::uint64_t area = 0;
    for (const auto& [x, edges] : events) {
        std::int64_t top = INT32_MIN;
        std::uint64_t height = 0;
        for (const auto& [lo, hi] : live) {
            if (hi <= top) continue;
            height += static_cast<std::uint64_t>(hi - std::max<std::int64_t>(top, lo));
            top = hi;
        }
        area += static_cast<std::uint64_t>(x - last_x) * height;
        last_x = x;
        for (const auto& edge : edges) {
            if (edge.add) live.insert(edge.span);
            else live.erase(live.find(edge.span));
        }
    }
    return static_cast<double>(area) / 1'000'000;
}

constexpr std::size_t max_bytes = 64 * 1024 * 1024;
constexpr std::size_t max_records = 100'000;

// A failed board read must still allow recovery of conversations. Returning
// an empty digest invalidates every preview, including on a short read.
std::string board_digest(const std::filesystem::path& path) {
    std::ifstream board(path, std::ios::binary | std::ios::ate);
    const auto length = board.tellg();
    if (length <= std::streamoff(0)) return {};
    std::string bytes(static_cast<std::size_t>(length), '\0');
    board.seekg(0);
    if (!board.read(bytes.data(), static_cast<std::streamsize>(length)) || board.peek() != EOF || board.bad())
        return {};
    return input_sha256(bytes);
}

void put(std::string& bytes, std::string_view field) {
    bytes += std::to_string(field.size());
    bytes += ':';
    if (bytes.size() > max_bytes || field.size() > max_bytes - bytes.size())
        throw std::length_error("Session too large");
    bytes += field;
}

std::string take(std::string_view& bytes) {
    std::size_t size = 0;
    const auto end = bytes.data() + bytes.size();
    const auto [ptr, ec] = std::from_chars(bytes.data(), end, size);
    if (ec != std::errc{} || ptr == end || *ptr != ':' || size > static_cast<std::size_t>(end - ptr - 1))
        throw std::runtime_error("Invalid session field length");
    bytes.remove_prefix(static_cast<std::size_t>(ptr - bytes.data()) + 1);
    std::string field(bytes.substr(0, size));
    bytes.remove_prefix(size);
    return field;
}

} // namespace

Ribbon summarize(const GhostDiff& diff, const std::set<std::string>& board_ids) {
    Ribbon out;
    if (diff.impedance_ohm && (!std::isfinite(*diff.impedance_ohm) || *diff.impedance_ohm <= 0))
        throw std::invalid_argument("Invalid impedance");
    out.impedance_ohm = diff.impedance_ohm;
    out.dimmed_entity_ids = board_ids;
    Events events;
    const auto collect = [&](const std::vector<Entity>& entities, int sign) {
        std::set<std::string> seen;
        for (const auto& entity : entities) {
            if (entity.id.empty() || entity.footprint.empty() || !seen.insert(entity.id).second)
                throw std::invalid_argument("Incomplete or duplicate Ghost Diff geometry");
            if (entity.via) out.via_delta += sign;
            out.touched_entity_ids.insert(entity.id);
            out.dimmed_entity_ids.erase(entity.id);
            for (const auto& t : entity.footprint) {
                if (t.left >= t.right || t.bottom >= t.top)
                    throw std::invalid_argument("Invalid Ghost Diff tile");
                events[t.left].push_back({{t.bottom, t.top}, true});
                events[t.right].push_back({{t.bottom, t.top}, false});
            }
        }
    };
    collect(diff.before, -1);
    collect(diff.after, 1);
    out.touched_area_mm2 = union_area(events);
    auto old = diff.drc_before;
    for (const auto& id : diff.drc_after) {
        const auto found = old.find(id);
        if (found == old.end()) ++out.new_drc_violations;
        else old.erase(found);
    }
    return out;
}

Inspector inspect(const std::function<Evidence()>& probe) {
    using ai_runtime::Isolation;
    const ai_runtime::SandboxPolicy policy;
    const auto os = policy.isolation;
    Evidence evidence;
    if (probe) {
        try {
            evidence = probe();
        } catch (const std::exception& e) {
            return {os, {}, false, std::string("Offline probe failed: ") + e.what()};
        }
    }
    const auto& a = evidence.sandbox;
    const bool isolated = a.sandbox_enforced && a.read_only_models && a.empty_environment &&
        a.memory_bytes && a.memory_bytes <= policy.memory_bytes && a.timeout_ms && a.timeout_ms <= policy.timeout_ms &&
        ((os == Isolation::AppContainer && a.app_container) ||
         (os == Isolation::Seatbelt && a.seatbelt) ||
         (os == Isolation::SeccompNetns && a.seccomp && a.netns));
    const bool verified = isolated && digest_ok(evidence.hrpack_sha256) && evidence.ed25519_verified &&
                          evidence.network_sockets == 0 && evidence.bytes_sent == 0;
    return {os, std::move(evidence), verified,
            verified ? "Offline Verified · 100% Offline · 0 bytes sent" : "Offline status unverified"};
}

void save(const std::filesystem::path& target, const Session& session) {
    std::string payload = "HRSESSION";
    if (session.conversations.size() + session.pinned_pdf_citations.size() + session.unapplied.size() > max_records)
        throw std::length_error("Too many session records");
    for (const auto& message : session.conversations) {
        payload += 'C';
        put(payload, message);
    }
    for (const auto& citation : session.pinned_pdf_citations) {
        payload += 'P';
        put(payload, citation);
    }
    for (const auto& diff : session.unapplied) {
        if (!digest_ok(diff.board_sha256) || diff.payload.empty())
            throw std::invalid_argument("Missing board digest or Ghost Diff");
        payload += diff.stale_requires_reverify ? 'S' : 'D';
        put(payload, diff.board_sha256);
        put(payload, diff.payload);
    }
    std::string error;
    if (!write_file_atomic(target, input_sha256(payload) + payload, &error))
        throw std::runtime_error(error);
}

bool PendingDiff::apply_allowed(const ai_progressive::Verification& verification,
                                std::string_view current_board_sha256, std::uint64_t revision) const {
    return !stale_requires_reverify && digest_ok(board_sha256) && board_sha256 == current_board_sha256 &&
           verification.can_apply(revision) && verification.result().candidate == payload;
}

Session recover(const std::filesystem::path& target, const std::filesystem::path& board_file) {
    std::ifstream in(target, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (size < std::streamoff(64) || size > std::streamoff(max_bytes + 64))
        throw std::runtime_error("Missing or invalid session file");
    std::string data(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    if (!in.read(data.data(), static_cast<std::streamsize>(data.size())) || in.peek() != EOF || in.bad())
        throw std::runtime_error("Incomplete session read");
    std::string_view payload(data);
    payload.remove_prefix(64);
    constexpr std::string_view magic = "HRSESSION";
    if (!payload.starts_with(magic) || input_sha256(payload) != data.substr(0, 64))
        throw std::runtime_error("Session integrity check failed");
    payload.remove_prefix(magic.size());
    Session out;
    std::string current_board_sha256;
    std::size_t count = 0;
    while (!payload.empty()) {
        if (++count > max_records) throw std::length_error("Too many session records");
        const char tag = payload.front();
        payload.remove_prefix(1);
        auto field = take(payload);
        if (tag == 'C') out.conversations.push_back(std::move(field));
        else if (tag == 'P') out.pinned_pdf_citations.push_back(std::move(field));
        else if (tag == 'D' || tag == 'S') {
            auto diff = take(payload);
            if (!digest_ok(field) || diff.empty()) throw std::runtime_error("Invalid restored Ghost Diff");
            if (out.unapplied.empty()) current_board_sha256 = board_digest(board_file);
            const bool stale = tag == 'S' || field != current_board_sha256;
            out.unapplied.push_back({std::move(field), std::move(diff), stale});
        } else throw std::runtime_error("Invalid session record");
    }
    return out;
}

YieldState update(Mode previous, Pressure p, const Controls& controls) {
    Mode mode = previous;
    const bool scratch_ok = p.scratch <= p.ram_free;
    const bool room = p.kv_bytes != 0 && scratch_ok && p.kv_bytes <= p.vram_free;
    if (p.heavy_render && mode == Mode::Running) {
        if (!controls.pause()) throw std::runtime_error("Background inference did not pause");
        mode = Mode::Paused;
        if (scratch_ok && p.kv_bytes) {
            const auto target = p.kv_bytes <= p.ram_free - p.scratch ? Mode::Ram : Mode::Nvme;
            if (controls.spill(target)) mode = target;
        }
    } else if (!p.heavy_render && mode != Mode::Running && room && controls.resume(mode)) {
        mode = Mode::Running;
    }
    const char* status = mode == Mode::Running ? "Inference running" :
                         mode == Mode::Ram ? "Paused, prefix in RAM" :
                         mode == Mode::Nvme ? "Paused, prefix on disk" : "Inference paused";
    return {mode, std::string(status) + " · " + std::to_string(p.ram_free / (1024 * 1024)) + " MiB RAM free"};
}

} // namespace kr::gui_ai_trust
