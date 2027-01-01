// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_fastpath_prefix_delta.hpp"
#include "kr/input_sha256.hpp"

#include <charconv>
#include <initializer_list>
#include <limits>
#include <stdexcept>

namespace kr::ai_fastpath {
namespace {

bool valid_sha(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

std::string hash_fields(std::initializer_list<std::string_view> fields) {
    std::string bytes;
    for (auto field : fields) {
        bytes += std::to_string(field.size());
        bytes += ':';
        bytes += field;
    }
    return input_sha256(bytes);
}

std::string lower(std::string word) {
    for (char& c : word)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return word;
}

void append(std::string& answer, const std::string& id) {
    if (!answer.empty()) answer += ", ";
    answer += id;
}

// Match the entire utterance. Keep identifiers and SI prefixes case-sensitive.
std::string lookup(const BoardIndex& index, std::string_view prompt) {
    constexpr std::string_view spaces = " \r\n\t";
    if (prompt.size() > 512) return {};
    prompt = prompt.substr(0, prompt.find_last_not_of(spaces) + 1);
    if (prompt.ends_with('?') || prompt.ends_with('.')) prompt.remove_suffix(1);
    std::vector<std::string> w;
    while (prompt.find_first_not_of(spaces) != prompt.npos) {
        prompt.remove_prefix(prompt.find_first_not_of(spaces));
        const auto end = prompt.find_first_of(spaces);
        w.emplace_back(prompt.substr(0, end));
        if (end == prompt.npos) break;
        prompt.remove_prefix(end);
    }

    if (w.size() == 7 && lower(w[0]) == "which" && lower(w[1]) == "net" &&
        lower(w[2]) == "is" && lower(w[4]) == "pin" && lower(w[6]) == "on") {
        const auto p = index.pin_nets.find({w[3], w[5]});
        if (p != index.pin_nets.end() && p->second.size() == 1 && !p->second.begin()->empty())
            return *p->second.begin();
        if (index.complete_connectivity)
            return p == index.pin_nets.end() ? "Pin not found." :
                   p->second.size() == 1 ? "Pin has no net." : "Ambiguous pin. Select a physical pad.";
    }
    if (w.size() == 4 && lower(w[0]) == "count" && lower(w[1]) == "vias" && lower(w[2]) == "on") {
        const auto p = index.via_counts.find(w[3]);
        if (p != index.via_counts.end()) return std::to_string(p->second);
        if (index.complete_connectivity) return "Net not found.";
    }
    std::string answer;
    if (w.size() == 5 && lower(w[0]) == "list" && lower(w[1]) == "all" &&
        (lower(w[4]) == "caps" || lower(w[4]) == "capacitors")) {
        const auto p = index.capacitors.find({w[2], w[3]});
        if (p == index.capacitors.end()) return {};
        for (const auto& ref : p->second) append(answer, ref);
        return p->second.empty() ? "None" : answer;
    }
    if (w.size() == 6 && lower(w[0]) == "which" && lower(w[1]) == "traces" &&
        lower(w[2]) == "exceed" && w[4] == "mV" && lower(w[5]) == "drop" && index.solver &&
        index.solver->electrical_topology_sha256 == index.revision.electrical_topology_sha256) {
        std::uint64_t mv = 0;
        const auto end = w[3].data() + w[3].size();
        const auto parsed = std::from_chars(w[3].data(), end, mv);
        if (parsed.ec != std::errc{} || parsed.ptr != end ||
            mv > std::numeric_limits<std::uint64_t>::max() / 1000) return {};
        for (const auto& [trace, uv] : index.solver->drop_uv)
            if (uv > mv * 1000) append(answer, trace);
        return answer.empty() ? "None" : answer;
    }
    return {};
}

} // namespace

Digests digest(const BoardFacts& f) {
    return {hash_fields({f.nets, f.pads, f.traces, f.vias, f.zones, f.clearances,
                         f.values, f.mpns, f.stackup, f.rules}),
            hash_fields({f.silkscreen, f.text, f.viewport, f.visibility})};
}

QueryResult query(const BoardIndex& index, std::string_view prompt) {
    using namespace std::chrono;
    const auto start = steady_clock::now();
    QueryResult result;
    if (valid_sha(index.revision.electrical_topology_sha256)) result.answer = lookup(index, prompt);
    if (!result.answer.empty()) result.route = Route::Direct;
    result.elapsed = duration_cast<microseconds>(steady_clock::now() - start);
    return result;
}

std::string QueryResult::badge() const {
    return (route == Route::Direct ? "Direct " : "Local AI ") + std::to_string(elapsed.count()) + " us";
}

PrefixUse acquire(ai_kv_offload::Slot0Manager& manager, const Digests& revision, const Prefix& prefix,
                  ai_kv_offload::Consumer consumer, std::uint64_t now_ms) {
    using ai_kv_quant::KvQuantType;
    using ai_kv_offload::Acquisition;
    auto key = prefix.key;
    key.board_sha256 = revision.electrical_topology_sha256;
    if (!prefix.full_prefix_tokens || prefix.cross_layer_sharing)
        throw std::invalid_argument("Slot 0 requires a non-empty, full-layer prefix");
    if (prefix.requested == KvQuantType::FP16)
        key.kv_quant_type = "f16";
    else if (prefix.requested == KvQuantType::Q8_0 && prefix.qualification.q8_0_qualified &&
             prefix.qualification.export_sha256 == key.model_pack_sha256)
        key.kv_quant_type = "q8_0";
    else
        throw std::invalid_argument("KV precision is not qualified for this model export");

    const auto lease = manager.acquire_slot0(key, consumer, now_ms);
    const bool hit = lease.result == Acquisition::HitGpu || lease.result == Acquisition::RestoredFromRam ||
                     lease.result == Acquisition::RestoredFromDisk;
    return {lease, hit ? prefix.full_prefix_tokens : 0, lease.id != 0 && !hit};
}

} // namespace kr::ai_fastpath
