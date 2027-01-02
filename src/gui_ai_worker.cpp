// SPDX-License-Identifier: AGPL-3.0-or-later
#include "gui_ai_worker.hpp"

#include <algorithm>
#include <array>
#include <sstream>
#include <charconv>
#include <fstream>
#include <stdexcept>
#ifdef KR_AI_OPENSSL
#include <openssl/pem.h>
#endif
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace kr::gui_ai {
using namespace ai_worker_proto;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace lm = local_ai_manager;

std::string format_npu_summary(const Response& caps) {
    if (caps.npu.detected) {
        std::string out = caps.npu.vendor.empty() ? "NPU" : caps.npu.vendor;
        if (!caps.npu.ep.empty()) out += " · " + caps.npu.ep;
        else if (!caps.npu.fallback_reason.empty()) out += " · fallback: " + caps.npu.fallback_reason;
        else out += " detected";
        if (!caps.npu.precision_mode.empty()) out += " (" + caps.npu.precision_mode + ")";
        return out;
    }
    for (const auto& device : caps.devices) {
        auto upper = device;
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (upper.find("NPU") != std::string::npos || upper.find("XDNA") != std::string::npos ||
            upper.find("VITISAI") != std::string::npos)
            return device;
    }
    return "NPU not present in worker probe";
}

fs::path sibling_worker() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    auto n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) throw std::runtime_error("Cannot locate GUI executable");
    return fs::path(path.substr(0, n)).parent_path() / "hyperroute-ai-worker.exe";
#elif defined(__APPLE__)
    uint32_t n = 0;
    _NSGetExecutablePath(nullptr, &n);
    std::string path(n, '\0');
    if (_NSGetExecutablePath(path.data(), &n)) throw std::runtime_error("Cannot locate GUI executable");
    return fs::canonical(path.c_str()).parent_path() / "hyperroute-ai-worker";
#else
    return fs::read_symlink("/proc/self/exe").parent_path() / "hyperroute-ai-worker";
#endif
}

namespace {
bool is_local_regular_file(const fs::path& candidate) {
    const auto u8 = candidate.u8string();
    const std::string text(u8.begin(), u8.end());
    if (!candidate.is_absolute() || text.starts_with("\\\\") || text.starts_with("//")) return false;
    std::error_code ec;
    const auto st = fs::symlink_status(candidate, ec);
    return !ec && fs::is_regular_file(st);
}
} // namespace

fs::path resolve_trusted_worker(const fs::path& explicit_path, const fs::path& app_dir_override) {
#ifdef _WIN32
    constexpr const char* kWorkerName = "hyperroute-ai-worker.exe";
#else
    constexpr const char* kWorkerName = "hyperroute-ai-worker";
#endif
    if (!explicit_path.empty()) {
        if (!is_local_regular_file(explicit_path)) {
            const auto u8 = explicit_path.u8string();
            throw std::runtime_error("Trusted local AI worker missing or untrusted: " +
                                     std::string(u8.begin(), u8.end()) +
                                     ". Reinstall HyperRoute so hyperroute-ai-worker sits beside the GUI.");
        }
        return explicit_path;
    }
    const fs::path base = !app_dir_override.empty() ? app_dir_override : sibling_worker().parent_path();
    const std::array<fs::path, 2> candidates = {base / kWorkerName, base / "bin" / kWorkerName};
    for (const auto& candidate : candidates) {
        if (is_local_regular_file(candidate)) return candidate;
    }
    const auto u8 = base.u8string();
    throw std::runtime_error("Trusted installed worker not found beside " + std::string(u8.begin(), u8.end()) +
                             ". Install the HyperRoute desktop package with " + std::string(kWorkerName) + ".");
}

lm::VerifyEd25519 TrustedKeyStore::load(const fs::path& file) {
#ifdef KR_AI_OPENSSL
    if (file.extension() != ".pub" || file.string().starts_with("\\\\") || file.string().starts_with("//") ||
        !fs::is_regular_file(fs::symlink_status(file)) || fs::file_size(file) > 4096)
        throw std::runtime_error("Choose a local Ed25519 PEM key named key_id.pub");
    std::ifstream in(file, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_mem_buf(bytes.data(), static_cast<int>(bytes.size())), BIO_free);
    if (!bio) throw std::runtime_error("Cannot read public key");
    std::shared_ptr<EVP_PKEY> key(PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr), EVP_PKEY_free);
    if (!key || EVP_PKEY_base_id(key.get()) != EVP_PKEY_ED25519)
        throw std::runtime_error("Expected an Ed25519 public key");
    return [key, name = file.stem().string()](std::string_view id, std::string_view message, std::string_view hex) {
        std::array<unsigned char, 64> signature{};
        if (id != name || hex.size() != signature.size() * 2) return false;
        for (auto& value : signature) {
            auto end = hex.data() + 2;
            auto result = std::from_chars(hex.data(), end, value, 16);
            if (result.ec != std::errc{} || result.ptr != end) return false;
            hex.remove_prefix(2);
        }
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        return ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
               EVP_DigestVerify(ctx.get(), signature.data(), signature.size(),
                                reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1;
    };
#else
    (void)file;
    throw std::runtime_error("Rebuild with OpenSSL Crypto to verify signing keys.");
#endif
}

std::optional<Response> Worker::read(std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto out = client_.read(timeout);
    // A cancel sent after the child emitted done has one additional response.
    // Consume only that exact ID, without renewing the caller's deadline.
    if (out && !late_cancel_.empty() && out->id == late_cancel_ &&
        out->event == Event::error && out->error == "not_active") {
        late_cancel_.clear();
        out = client_.read(std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
    }
    return out;
}

Response Worker::call(Request req, Event expected, std::chrono::milliseconds timeout) {
    req.id = std::to_string(++sequence_);
    client_.send(req);
    auto out = read(timeout);
    if (!out || out->id != req.id) throw std::runtime_error("Local worker timed out or lost synchronization");
    if (out->event != expected) throw std::runtime_error("Local worker: " + out->error);
    return *out;
}

Worker::Worker(const fs::path& path, bool fixture) : client_(path, fixture) {
    caps = call({}, Event::capabilities, 3s);
    if (!caps.sandbox_enforced || caps.fixture != fixture || caps.locality != "100% LOCAL · ZERO NETWORK")
        throw std::runtime_error("Worker isolation could not be verified");
    if (fixture) load({}, {});
}

lm::SelfTestReport Worker::test() {
    chat_qualified_ = false;
    Request req;
    req.op = Operation::self_test;
    const auto start = std::chrono::steady_clock::now();
    const auto out = call(req, Event::self_test, 30s);
    if (!out.sandbox_enforced || out.fixture != caps.fixture || out.locality != caps.locality)
        throw std::runtime_error("Worker locality changed during self-test");
    last_self_test_ = out;
    has_self_test_ = true;
    const auto elapsed = static_cast<unsigned>((std::chrono::steady_clock::now() - start) / 1ms);
    lm::SelfTestReport report;
    const bool runtime = !caps.fixture && caps.llamacpp && out.runtime_ok;
    const bool pack = runtime && loaded_ && out.model_loaded && !score_only();
    const bool known_ok = pack && out.grounded_json;
    const bool refusal_ok = pack && out.missing_input_refused;
    auto add = [&](lm::Probe probe, bool passed, std::string reason) {
        const auto result = passed ? lm::Outcome::Pass : pack ? lm::Outcome::Fail : lm::Outcome::Degraded;
        report.outcome = std::max(report.outcome, result);
        report.probes.push_back({probe, result, elapsed, passed ? "" : std::move(reason)});
    };
    std::string health_reason;
    if (caps.fixture) health_reason = "Fixture mode only. Not installed-host evidence; chat disabled.";
    else if (score_only()) health_reason = "Scorer-only pack loaded. Chat requires a qualified chat model.";
    else if (!runtime) health_reason = "No inference runtime compiled for chat.";
    else if (!pack) health_reason = load_error_.empty() ? "No loaded chat model." : ("Pack load failed: " + load_error_);
    else if (!approved_) health_reason = "Pack is not release-qualified.";
    add(lm::Probe::Health, pack && approved_, std::move(health_reason));
    add(lm::Probe::Grounding, known_ok, pack ? "Known-answer probe failed." : "Not run without a loaded chat model.");
    add(lm::Probe::Refusal, refusal_ok, pack ? "Missing-fact refusal probe failed." : "Not run without a loaded chat model.");
    chat_qualified_ = !caps.fixture && pack && approved_ && known_ok && refusal_ok &&
                      report.outcome == lm::Outcome::Pass;
    return report;
}

void Worker::installed_at(const fs::path& directory) {
    if (payload_.empty()) return;
    const auto path = (directory / payload_).u8string();
    model_.pack_path.assign(path.begin(), path.end());
}

void Worker::load(const fs::path& directory, const lm::Manifest& pack) {
    loaded_ = false;
    scorer_loaded_ = false;
    vision_loaded_ = false;
    approved_ = !caps.fixture && pack.approved();
    chat_qualified_ = false;
    load_error_.clear();
    model_.op = Operation::load_model;
    model_.context_size = 8192;
    model_.pack_path.clear();
    model_.sha256.clear();
    payload_.clear();
    try {
        if (caps.fixture) {
            model_.pack_path = "fixture";
        } else {
            const bool score = pack.tier == lm::Tier::Tier1_OnnxMicro;
            if (score ? !caps.onnxruntime : !caps.llamacpp)
                throw std::runtime_error(score ? "Rebuild worker with ONNX Runtime for scorer packs"
                                               : "Rebuild worker with llama.cpp for chat packs");
            for (const auto& file : pack.files) {
                if (!file.path.ends_with(score ? ".onnx" : ".gguf")) continue;
                if (!model_.pack_path.empty()) throw std::runtime_error("Ambiguous model payload");
                payload_ = fs::path(std::u8string(file.path.begin(), file.path.end()));
                installed_at(directory);
                model_.sha256 = file.sha256;
            }
            if (model_.pack_path.empty()) throw std::runtime_error("No matching model payload");
            if (score) {
                model_.op = Operation::onnx_score;
                model_.features = {0, 0};
                call(model_, Event::score, 2s);
                scorer_loaded_ = true;
                return;
            }
        }
        const auto loaded = call(model_, Event::loaded, 120s);
        loaded_ = !caps.fixture;
        caps.plan = loaded.plan;
        caps.kv_residency = loaded.kv_residency.empty() ? "resident" : loaded.kv_residency;
        caps.snapshot_bytes = loaded.snapshot_bytes;
        prefix_board_.clear();
    } catch (const std::exception& e) {
        load_error_ = e.what();
        loaded_ = false;
        scorer_loaded_ = false;
        chat_qualified_ = false;
        throw;
    }
}

Response Worker::apply_plan(std::string kv_type, std::optional<bool> flash_attn, int n_cpu_moe) {
    model_.kv_type = std::move(kv_type);
    model_.flash_attn = flash_attn;
    model_.n_cpu_moe = std::max(0, n_cpu_moe);
    if (!model_.pack_path.empty() && model_.op == Operation::load_model) {
        const auto loaded = call(model_, Event::loaded, 120s);
        caps.plan = loaded.plan;
        caps.kv_residency = loaded.kv_residency.empty() ? "resident" : loaded.kv_residency;
        caps.snapshot_bytes = loaded.snapshot_bytes;
        prefix_board_.clear();
        return loaded;
    }
    Response out;
    out.event = Event::loaded;
    out.plan.kv_type = model_.kv_type;
    out.plan.flash_attn_mode = model_.flash_attn ? (*model_.flash_attn ? "on" : "off") : "auto";
    out.plan.n_cpu_moe = model_.n_cpu_moe;
    caps.plan = out.plan;
    return out;
}

Response Worker::prewarm_board(const std::string& board_hash, const std::string& prefix_text) {
    if (!supports_kv_offload() || board_hash.empty() || prefix_text.empty())
        throw std::runtime_error("Board prefix prewarming unavailable.");
    Request req;
    req.op = Operation::prewarm_board;
    req.board_sha256 = board_hash;
    req.prefix_text = prefix_text;
    req.slot_id = 0;
    const auto out = call(req, Event::done, 30s);
    if (out.prewarmed) {
        prefix_board_ = board_hash;
        caps.kv_residency = "resident";
        caps.snapshot_bytes = 0;
    }
    return out;
}

Response Worker::evict_kv(const std::string& storage) {
    if (!supports_kv_offload() || prefix_board_.empty())
        throw std::runtime_error("No warm board prefix to offload.");
    Request req;
    req.op = Operation::evict_kv;
    req.board_sha256 = prefix_board_;
    req.storage = storage;
    const auto out = call(req, Event::done, 5s);
    caps.kv_residency = out.kv_residency;
    caps.snapshot_bytes = out.snapshot_bytes;
    return out;
}

Response Worker::restore_kv() {
    if (!supports_kv_offload() || prefix_board_.empty())
        throw std::runtime_error("No evicted board prefix to restore.");
    Request req;
    req.op = Operation::restore_kv;
    req.board_sha256 = prefix_board_;
    const auto out = call(req, Event::done, 5s);
    caps.kv_residency = out.kv_residency.empty() ? "resident" : out.kv_residency;
    caps.snapshot_bytes = out.snapshot_bytes;
    return out;
}

bool Worker::stream(const ai_copilot::InferenceRequest& request, const std::string& hash,
                    const std::function<void(std::string)>& emit) {
    if (score_only()) {
        throw std::runtime_error("Scorer-only pack cannot answer chat questions. Load a qualified chat pack.");
    }
    bool prewarmed = false;
    if (supports_kv_offload() && !hash.empty() && !request.context.board_prefix.empty() && !*request.cancelled) {
        if (prefix_board_ != hash) {
            prewarm_board(hash, request.context.board_prefix);
            prewarmed = true;
        } else prewarmed = true;
    }
    Request req;
    req.op = Operation::infer_stream;
    req.id = std::to_string(++sequence_);
    req.board_sha256 = hash;
    req.prompt = prewarmed ? (request.context.selection_focus + "\n" + request.question)
                           : (request.context.board_prefix + "\n" + request.context.selection_focus + "\n" + request.question);
    client_.send(req);
    bool cancelling = false;
    auto deadline = std::chrono::steady_clock::now() + 90s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (*request.cancelled && !cancelling) {
            Request cancel;
            cancel.op = Operation::cancel;
            cancel.id = req.id;
            client_.send(cancel);
            cancelling = true;
            deadline = std::chrono::steady_clock::now() + 2s;
        }
        auto out = read(20ms);
        if (!out) continue;
        if (cancelling && !out->cancelled && (out->event == Event::done || out->event == Event::error))
            late_cancel_ = req.id;
        if (out->id != req.id) throw std::runtime_error("Worker stream ID mismatch");
        if (out->event == Event::done) {
            if (!cancelling && !hash.empty() && out->prewarmed) {
                prefix_board_ = hash;
                caps.kv_residency = "resident";
                caps.snapshot_bytes = 0;
            }
            return out->kv_cache_hit;
        }
        if (out->event != Event::token) throw std::runtime_error("Local inference: " + out->error);
        if (!cancelling) emit(out->token);
    }
    throw std::runtime_error("Worker stream timed out");
}
}
