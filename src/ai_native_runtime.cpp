// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_native_runtime.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::ai_runtime {
namespace {

constexpr std::array order{Backend::Vulkan, Backend::Metal, Backend::ROCm, Backend::CUDA,
                           Backend::DirectML, Backend::CPU_AVX2, Backend::CPU_NEON, Backend::CPU_SCALAR};

bool confined(const SandboxPolicy& policy, const SandboxAttestation& observed) {
    const bool isolated = observed.sandbox_enforced &&
        ((policy.isolation == Isolation::AppContainer && observed.app_container) ||
         (policy.isolation == Isolation::Seatbelt && observed.seatbelt) ||
         (policy.isolation == Isolation::SeccompNetns && observed.seccomp && observed.netns));
    return (!policy.require_network_isolation || isolated) &&
           observed.empty_environment && observed.read_only_models &&
           observed.memory_bytes && observed.memory_bytes <= policy.memory_bytes &&
           observed.timeout_ms && observed.timeout_ms <= policy.timeout_ms;
}

bool available(WorkerHost& host, Engine engine) {
    if (engine == Engine::OnnxRuntime) return host.has_export(engine, "OrtGetApiBase");
    for (const auto* symbol : {"llama_model_load_from_file", "llama_init_from_model",
                               "llama_decode", "llama_sampler_init_grammar"}) {
        if (!host.has_export(engine, symbol)) return false;
    }
    return true;
}

// Compile the closed productions below into both GBNF and a finite automaton.
// Fragments are wired once. Unlabelled edges consume no input. A sampler only
// needs the current reachable states, never a copy or reparse of the prefix.
using State = std::size_t;
using Bytes = std::bitset<256>;
struct Node {
    std::vector<State> epsilon;
    Bytes bytes;
    State next = 0;
};

struct Fragment {
    State first, last;
    std::string text;
};

struct Grammar {
    std::vector<Node> nodes;
    Fragment root;

    State node() {
        nodes.emplace_back();
        return nodes.size() - 1;
    }

    Fragment literal(std::string_view value) {
        const State first = node();
        std::string text = "\"";
        for (unsigned char c : value) {
            if (c == '"' || c == '\\') text += '\\';
            text += static_cast<char>(c);
            nodes.back().bytes.set(c);
            const State next = node();
            nodes[next - 1].next = next;
        }
        return {first, nodes.size() - 1, text + '"'};
    }

    Fragment character(std::string text, Bytes bytes, unsigned count = 1, unsigned extra = 0) {
        const State first = node();
        for (unsigned i = 0; i < count + extra; ++i) {
            const State next = node();
            nodes[next - 1].bytes = bytes;
            nodes[next - 1].next = next;
        }
        for (State i = first + count; i < first + count + extra; ++i)
            nodes[i].epsilon.push_back(first + count + extra);
        if (extra) text += "{" + std::to_string(count) + "," + std::to_string(count + extra) + "}";
        else if (count > 1) text += "{" + std::to_string(count) + "}";
        return {first, nodes.size() - 1, std::move(text)};
    }

    // Only the fixed ASCII ranges used below, with a literal '-' at the end.
    Fragment chars(std::string_view ranges, unsigned count = 1, unsigned extra = 0) {
        Bytes bytes;
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            const unsigned first = ranges[i];
            if (i + 2 < ranges.size() && ranges[i + 1] == '-') i += 2;
            for (unsigned c = first; c <= static_cast<unsigned>(ranges[i]); ++c) bytes.set(c);
        }
        return character("[" + std::string(ranges) + "]", bytes, count, extra);
    }

    Fragment sequence(std::initializer_list<Fragment> parts) {
        auto result = *parts.begin();
        for (auto it = parts.begin() + 1; it != parts.end(); ++it) {
            nodes[result.last].epsilon.push_back(it->first);
            result.last = it->last;
            result.text += " " + it->text;
        }
        return result;
    }

    Fragment choice(std::initializer_list<Fragment> parts) {
        Fragment result{node(), node(), "("};
        for (const auto& part : parts) {
            nodes[result.first].epsilon.push_back(part.first);
            nodes[part.last].epsilon.push_back(result.last);
            if (result.text.size() > 1) result.text += " | ";
            result.text += part.text;
        }
        result.text += ")";
        return result;
    }

    Fragment quantify(Fragment part, char op) {
        // Keep the bypass outside the fragment. Jumping directly to the
        // inner end can enter a nested repetition through its back edge.
        Fragment result{node(), node(), "(" + part.text + ")" + op};
        nodes[result.first].epsilon.push_back(part.first);
        nodes[part.last].epsilon.push_back(result.last);
        if (op != '+') nodes[result.first].epsilon.push_back(result.last);
        if (op != '?') nodes[part.last].epsilon.push_back(part.first);
        return result;
    }

    Fragment identifier() { return chars("A-Za-z0-9_./+-", 1, 95); }

    Fragment positive() {
        // All page numbers and micrometre values must fit a signed 32-bit field.
        return sequence({chars("1-9"), chars("0-9", 0, 8)});
    }

    Fragment integer() {
        return choice({literal("0"), sequence({quantify(literal("-"), '?'), positive()})});
    }

    Fragment string_value() {
        // A raw non-ASCII scalar occupies one transition. advance validates
        // its full UTF-8 encoding. Escaped surrogates are excluded.
        Bytes raw;
        for (unsigned c = 32; c < 256; ++c) raw.set(c);
        raw.reset('"').reset('\\');
        auto unicode = sequence({literal("\\u"), choice({
            sequence({chars("0-9a-ce-fA-CE-F"), chars("0-9a-fA-F", 3)}),
            sequence({chars("dD"), chars("0-7"), chars("0-9a-fA-F", 2)})})});
        auto escape = sequence({literal("\\"), choice({literal("\""), literal("\\"), chars("/bfnrt")})});
        auto unit = choice({character(R"([^"\\\x00-\x1f])", raw), escape, unicode});
        return sequence({literal("\""), quantify(unit, '+'), literal("\"")});
    }

    Fragment tool() {
        return choice({
            sequence({literal(R"({"tool":"lookup_part","arguments":{"ref":")"), identifier(), literal("\"}}")}),
            sequence({literal(R"({"tool":"check_opens","arguments":{"net":")"), identifier(), literal("\"}}")}),
            sequence({literal(R"({"tool":"datasheet_page","arguments":{"ref":")"), identifier(),
                      literal(R"(","page":)"), positive(), literal("}}")})});
    }

    Fragment citation() {
        return sequence({literal("\"["), choice({literal("ref:"), literal("net:"), literal("finding:"),
                                                literal("datasheet:")}), identifier(), literal("]\"")});
    }

    Fragment response() {
        auto citations = sequence({citation(), quantify(sequence({literal(","), citation()}), '*')});
        auto abstain = sequence({literal(R"(,"abstain":{"reason":)"), string_value(), literal("}")});
        return sequence({literal(R"({"answer":)"), string_value(), literal(R"(,"citations":[)"),
                         quantify(citations, '?'), literal("]"), quantify(abstain, '?'), literal("}")});
    }

    Fragment operation() {
        return choice({
            sequence({literal(R"({"op":"move_component","ref":")"), identifier(),
                      literal(R"(","dx_um":)"), integer(), literal(R"(,"dy_um":)"), integer(), literal("}")}),
            sequence({literal(R"({"op":"set_track_width","net":")"), identifier(),
                      literal(R"(","width_um":)"), positive(), literal("}")})});
    }

    Fragment patch() {
        return sequence({literal(R"({"board_sha256":")"), chars("0-9a-f", 64),
                         literal(R"(","operations":[)"), operation(),
                         quantify(sequence({literal(","), operation()}), '*'),
                         literal(R"(],"rationale":)"), string_value(), literal("}")});
    }

    explicit Grammar(SchemaKind schema) {
        switch (schema) {
        case SchemaKind::ToolCallEnvelope: root = tool(); break;
        case SchemaKind::CopilotResponseWithCitations: root = response(); break;
        case SchemaKind::AutoFixPatchCard: root = patch(); break;
        }
        root.text = "root ::= " + root.text + "\n";
    }

    void close(std::vector<State>& states) const {
        for (std::size_t i = 0; i < states.size(); ++i) {
            for (const auto next : nodes[states[i]].epsilon) {
                if (std::find(states.begin(), states.end(), next) == states.end()) states.push_back(next);
            }
        }
    }
};

const Grammar& grammar(SchemaKind schema) {
    static const std::array grammars{Grammar(SchemaKind::ToolCallEnvelope),
                                     Grammar(SchemaKind::CopilotResponseWithCitations),
                                     Grammar(SchemaKind::AutoFixPatchCard)};
    return grammars.at(static_cast<std::size_t>(schema));
}

}  // namespace

std::string generate_gbnf_grammar(SchemaKind schema) {
    return grammar(schema).root.text;
}

IncrementalGrammarGuard::IncrementalGrammarGuard(SchemaKind schema)
    : schema_(schema), states_{grammar(schema).root.first} {
    grammar(schema).close(states_);
}

bool IncrementalGrammarGuard::advance(std::string_view token) {
    const auto& g = grammar(schema_);
    std::vector<State> next;
    for (unsigned char c : token) {
        if (remaining_) {
            if (c < low_ || c > high_) return false;
            --remaining_;
            low_ = 0x80;
            high_ = 0xbf;
            continue;
        }
        if (c >= 0x80) {
            if (c < 0xc2 || c > 0xf4) return false;
            remaining_ = c <= 0xdf ? 1 : c <= 0xef ? 2 : 3;
            if (c == 0xe0) low_ = 0xa0;
            if (c == 0xed) high_ = 0x9f;
            if (c == 0xf0) low_ = 0x90;
            if (c == 0xf4) high_ = 0x8f;
        }
        next.clear();
        for (const auto state : states_) {
            const auto& node = g.nodes[state];
            if (node.bytes.test(c)) next.push_back(node.next);
        }
        if (next.empty()) return false;
        g.close(next);
        states_.swap(next);
    }
    return !token.empty();
}

bool IncrementalGrammarGuard::allows(std::string_view token) const {
    return IncrementalGrammarGuard(*this).advance(token);
}

std::vector<bool> IncrementalGrammarGuard::mask(std::span<const std::string_view> candidates) const {
    std::vector<bool> allowed;
    allowed.reserve(candidates.size());
    for (auto token : candidates) allowed.push_back(allows(token));
    return allowed;
}

bool IncrementalGrammarGuard::accept(std::string_view token) {
    auto candidate = *this;
    if (!candidate.advance(token)) return false;
    *this = std::move(candidate);
    return true;
}

bool IncrementalGrammarGuard::complete() const {
    const auto last = grammar(schema_).root.last;
    return !remaining_ && std::find(states_.begin(), states_.end(), last) != states_.end();
}

Handshake launch_worker(const WorkerConfig& config, WorkerHost& host) {
    Handshake result;
    result.config = config;
    const auto& gbnf = grammar(config.schema).root.text;
    result.grammar_sha256 = input_sha256(gbnf);
    if (!config.sandbox.memory_bytes || !config.sandbox.timeout_ms) {
        result.status = RuntimeStatus::SandboxRefused;
        return result;
    }
    try {
        const auto attestation = host.prepare(config);
        if (!attestation) return result;
        result.observed = *attestation;
        if (!confined(config.sandbox, *attestation)) {
            result.status = RuntimeStatus::SandboxRefused;
            return result;
        }
        if (!available(host, config.engine)) return result;
        for (auto backend : order) {
            result.attempted.push_back(backend);
            if (host.start(config.engine, backend,
                           config.engine == Engine::LlamaGguf ? std::string_view(gbnf) : std::string_view{})) {
                result.backend = backend;
                result.status = RuntimeStatus::Ready;
                break;
            }
        }
    } catch (const std::exception&) {
        // Lost supervisor or optional library. Never retry outside confinement.
        return result;
    }
    return result;
}

namespace {

bool digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

bool same_revision(const KvPrefixKey& a, const KvPrefixKey& b) {
    return a.board_sha256 == b.board_sha256 && a.rules_sha256 == b.rules_sha256 &&
           a.datasheet_bundle_sha256 == b.datasheet_bundle_sha256 && a.stackup_sha256 == b.stackup_sha256;
}

}  // namespace

KvPrefixSlotManager::KvPrefixSlotManager(std::size_t max_slots, std::size_t max_kv_bytes)
    : max_slots_(max_slots), max_bytes_(max_kv_bytes) {}

KvResult KvPrefixSlotManager::lookup(const KvPrefixKey& key) {
    const bool valid = digest(key.model_pack_sha256) && digest(key.board_sha256) &&
                       digest(key.rules_sha256) && digest(key.datasheet_bundle_sha256) &&
                       (key.stackup_sha256.empty() || digest(key.stackup_sha256));
    const bool stale = current_ && (!valid || !same_revision(*current_, key));
    if (stale) {
        stats_.invalidations += slots_.size();
        slots_.clear();
        stats_.slots = stats_.bytes = 0;
    }
    if (valid) current_ = key;
    else current_.reset();
    const auto it = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) { return s.key == key; });
    if (it == slots_.end()) {
        ++stats_.misses;
        return {stale ? KvLookup::InvalidatedStale : KvLookup::Miss, 0, {}};
    }
    slots_.splice(slots_.begin(), slots_, it);
    ++stats_.hits;
    stats_.reused_tokens += it->tokens;
    return {KvLookup::Hit, it->tokens, it->state};
}

bool KvPrefixSlotManager::store(const KvPrefixKey& key, std::size_t tokens, std::span<const std::byte> state) {
    if (!current_ || *current_ != key || !tokens || state.empty() || !max_slots_ || state.size() > max_bytes_)
        return false;

    Slot snapshot{key, tokens, {state.begin(), state.end()}};
    const auto it = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& s) { return s.key == key; });
    if (it != slots_.end()) {
        stats_.bytes -= it->state.size();
        slots_.erase(it);
    }
    while (slots_.size() >= max_slots_ || stats_.bytes > max_bytes_ - state.size()) {
        stats_.bytes -= slots_.back().state.size();
        slots_.pop_back();
        ++stats_.evictions;
    }
    slots_.push_front(std::move(snapshot));
    stats_.bytes += state.size();
    stats_.slots = slots_.size();
    return true;
}

DraftVerification verify_draft_tokens(std::span<const Token> draft, std::span<const Token> batch,
                                      std::size_t output_tokens, const GreedyReplay& replay) {
    const auto required = draft.size() < output_tokens ? draft.size() + 1 : output_tokens;
    if (batch.size() != required) throw std::invalid_argument("Incomplete or oversized verification batch");

    DraftVerification result;
    result.proposed = draft.size();
    const auto match = std::mismatch(draft.begin(), draft.end(), batch.begin(), batch.end());
    result.accepted = static_cast<std::size_t>(match.first - draft.begin());
    result.output.assign(draft.begin(), match.first);
    if (!draft.empty()) result.acceptance_rate = static_cast<double>(result.accepted) / draft.size();
    if (!output_tokens) return result;

    // Only the correction or bonus is still conditioned on the right prefix.
    // Later logits in this batch may already depend on a rejected token.
    if (match.second != batch.end()) result.output.push_back(*match.second);
    result.target_passes = 1;
    while (result.output.size() < output_tokens) {
        result.output.push_back(replay(result.output));
        ++result.target_passes;
    }
    result.effective_speedup = static_cast<double>(output_tokens) / result.target_passes;
    return result;
}

DraftVerification verify_draft_tokens(std::span<const Token> draft, std::span<const Token> target) {
    const auto batch = draft.size() < target.size() ? target.first(draft.size() + 1) : target;
    return verify_draft_tokens(draft, batch, target.size(),
                               [target](std::span<const Token> prefix) { return target[prefix.size()]; });
}

std::string telemetry_json(const Handshake& worker, const KvStats& kv, const DraftVerification& draft) {
    static constexpr std::array engines{"llama.cpp", "ONNX Runtime C API"};
    static constexpr std::array schemas{"ToolCallEnvelope", "CopilotResponseWithCitations", "AutoFixPatchCard"};
    static constexpr std::array statuses{"Ready", "BackendUnavailable", "SandboxRefused"};
    static constexpr std::array profiles{"AppContainer", "Seatbelt", "seccomp+netns", "Unsupported"};
    static constexpr std::array backends{"Vulkan", "Metal", "ROCm", "CUDA", "DirectML",
                                         "CPU_AVX2", "CPU_NEON", "CPU_SCALAR"};
    const auto& config = worker.config;
    const auto& policy = config.sandbox;
    const auto& observed = worker.observed;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(17)
        << R"({"schema_version":1,"worker":")" << config.executable << R"(","engine":")"
        << engines.at(static_cast<unsigned>(config.engine))
        << R"(","schema":")" << schemas.at(static_cast<unsigned>(config.schema))
        << R"(","grammar_sha256":")" << worker.grammar_sha256
        << R"(","status":")" << statuses.at(static_cast<unsigned>(worker.status))
        << R"(","backend":)";
    if (worker.backend) out << '"' << backends.at(static_cast<unsigned>(*worker.backend)) << '"';
    else out << "null";
    out << R"(,"attempted":[)";
    for (std::size_t i = 0; i < worker.attempted.size(); ++i) {
        if (i) out << ',';
        out << '"' << backends.at(static_cast<unsigned>(worker.attempted[i])) << '"';
    }
    out << R"(],"sandbox":{"isolation":")" << profiles.at(static_cast<unsigned>(policy.isolation))
        << R"(","require_network_isolation":)" << policy.require_network_isolation
        << R"(,"empty_environment":)" << policy.environment.empty()
        << R"(,"read_only_models":)" << policy.read_only_models
        << R"(,"memory_bytes":)" << policy.memory_bytes << R"(,"timeout_ms":)" << policy.timeout_ms
        << R"(},"attestation":{"sandbox_enforced":)" << observed.sandbox_enforced
        << R"(,"app_container":)" << observed.app_container << R"(,"seatbelt":)" << observed.seatbelt
        << R"(,"seccomp":)" << observed.seccomp << R"(,"netns":)" << observed.netns
        << R"(,"empty_environment":)" << observed.empty_environment
        << R"(,"read_only_models":)" << observed.read_only_models
        << R"(,"memory_bytes":)" << observed.memory_bytes << R"(,"timeout_ms":)" << observed.timeout_ms
        << R"(},"kv":{"slots":)" << kv.slots << R"(,"bytes":)" << kv.bytes
        << R"(,"hits":)" << kv.hits << R"(,"misses":)" << kv.misses
        << R"(,"invalidations":)" << kv.invalidations << R"(,"evictions":)" << kv.evictions
        << R"(,"reused_tokens":)" << kv.reused_tokens
        << R"(},"draft":{"proposed":)" << draft.proposed << R"(,"accepted":)" << draft.accepted
        << R"(,"output_tokens":)" << draft.output.size() << R"(,"target_passes":)" << draft.target_passes
        << R"(,"acceptance_rate":)" << draft.acceptance_rate
        << R"(,"effective_speedup":)" << draft.effective_speedup << "}}";
    return out.str();
}

}  // namespace kr::ai_runtime
