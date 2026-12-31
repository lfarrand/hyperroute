// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_trusted_framing_compact.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace kr::ai_framing {
namespace {
class Builder {
    const Vocabulary& vocab_;
    Tokens ids_;

    void boundary(std::string_view marker) {
        const auto control = vocab_.tokenize(marker, true);
        if (control.size() != 1 || control.front() < 0 || !vocab_.is_control(control.front()))
            throw std::invalid_argument("Unsupported chat boundary");
        ids_.push_back(control.front());
    }
    void literal(std::string_view text, bool retry = true) {
        auto ids = vocab_.tokenize(text, false);
        if (ids.empty() ||
            std::any_of(ids.begin(), ids.end(), [&](Token id) { return id < 0 || vocab_.is_control(id); })) {
            // Some GGUFs classify thinking markers as added ordinary tokens
            // even with parse_special=false. Preserve every byte, splitting
            // after '<' to prevent an added-token match on the second pass.
            if (!retry || text.find('<') == text.npos) throw std::invalid_argument("Invalid literal tokenization");
            while (!text.empty()) {
                const auto pos = text.find('<');
                const auto size = pos == text.npos ? text.size() : pos + 1;
                literal(text.substr(0, size), false);
                text.remove_prefix(size);
            }
            return;
        }
        ids_.insert(ids_.end(), ids.begin(), ids.end());
    }

public:
    explicit Builder(const Vocabulary& vocab) : vocab_(vocab) {}
    void message(Role role, const std::string& text) {
        static constexpr std::array roles{"system\n", "user\n", "assistant\n"};
        boundary("<|im_start|>");
        // Keep adjacent ordinary bytes together. BPE can merge the template
        // newline with leading whitespace from the body.
        literal(roles.at(static_cast<std::size_t>(role)) + text);
        boundary("<|im_end|>");
        literal("\n");
    }
    void generation(Thinking thinking) {
        boundary("<|im_start|>");
        literal("assistant\n");
        if (thinking == Thinking::Disabled) {
            boundary("<think>");
            literal("\n\n");
            boundary("</think>");
            literal("\n\n");
        }
    }
    Tokens take() { return std::move(ids_); }
};

// Byte counts make arbitrary UTF-8, newlines and field-like labels unambiguous.
void record(std::string& out, std::string_view kind, std::string_view key, std::string_view value) {
    out += kind;
    for (auto field : {key, value}) {
        out += ' ';
        out += std::to_string(field.size());
        out += ':';
        out += field;
    }
    out += '\n';
}
}  // namespace

Tokens frame(const Vocabulary& vocab, std::span<const Message> messages, Thinking thinking) {
    Builder builder(vocab);
    for (const auto& m : messages) builder.message(m.role, m.text);
    builder.generation(thinking);
    return builder.take();
}

Context compact(const Vocabulary& vocab, const Pins& pins, std::span<const Turn> history,
                std::string_view question, Budget b, Thinking thinking) {
    if (!b.threshold || b.threshold > b.capacity || b.reserve >= b.capacity)
        throw std::invalid_argument("Invalid KV budget");
    const auto limit = b.capacity - b.reserve;
    const auto target = std::min(b.threshold, limit);
    std::string pinned;
    record(pinned, "selection", {}, pins.selection);
    for (const auto& [id, value] : pins.drc) record(pinned, "DRC", id, value);
    for (const auto& [id, value] : pins.erc) record(pinned, "ERC", id, value);
    for (const auto& [id, value] : pins.intent) record(pinned, ".hrintent.json", id, value);
    const auto tail = [&](const std::string& capsule) {
        Builder builder(vocab);
        builder.message(Role::User, capsule + "Question\n" + std::string(question));
        builder.generation(thinking);
        return builder.take();
    };
    Context out;
    out.capsule = pinned;
    out.ids = tail(pinned);
    if (out.ids.size() > limit) throw std::length_error("Pinned context exceeds the KV budget");

    std::vector<Tokens> recent;
    auto remaining = target - std::min(target, out.ids.size());
    out.folded = history.size();
    while (out.folded > 0 && remaining > 0) {
        if (out.folded == 1 && b.occupied >= b.threshold) break;
        const auto& turn = history[out.folded - 1];
        Builder builder(vocab);
        builder.message(Role::User, turn.question);
        builder.message(Role::Assistant, turn.answer);
        auto ids = builder.take();
        if (ids.size() > remaining) break;
        remaining -= ids.size();
        recent.push_back(std::move(ids));
        --out.folded;
    }

    Facts facts;
    for (const auto& turn : history.first(out.folded))
        for (const auto& [key, value] : turn.facts) facts[key] = value;
    // Prefer compact observations over a raw turn when the two compete.
    while (!facts.empty()) {
        std::string capsule = pinned;
        std::vector<std::size_t> ends{pinned.size()};
        for (const auto& [key, value] : facts) {
            record(capsule, "fact", key, value);
            ends.push_back(capsule.size());
        }
        auto ids = tail(capsule);
        if (ids.size() <= (recent.empty() ? limit : remaining + out.ids.size())) {
            out.capsule = std::move(capsule);
            out.ids = std::move(ids);
            break;
        }
        if (recent.empty()) {
            // Search whole record boundaries. Retokenize each candidate since
            // byte counts cannot predict BPE merges at the question boundary.
            std::size_t kept = 0, rejected = facts.size();
            while (rejected - kept > 1) {
                const auto mid = kept + (rejected - kept) / 2;
                auto candidate = tail(capsule.substr(0, ends[mid]));
                if (candidate.size() <= limit) {
                    kept = mid;
                    out.ids = std::move(candidate);
                } else
                    rejected = mid;
            }
            out.capsule = capsule.substr(0, ends[kept]);
            out.omitted_facts = facts.size() - kept;
            break;
        }
        remaining += recent.back().size();
        recent.pop_back();
        for (const auto& [key, value] : history[out.folded++].facts) facts[key] = value;
    }
    Tokens all;
    for (auto it = recent.rbegin(); it != recent.rend(); ++it) all.insert(all.end(), it->begin(), it->end());
    all.insert(all.end(), out.ids.begin(), out.ids.end());
    out.ids = std::move(all);
    return out;
}
}  // namespace kr::ai_framing
