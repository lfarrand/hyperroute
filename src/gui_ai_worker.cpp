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
    Request req;
    req.op = Operation::self_test;
    const auto start = std::chrono::steady_clock::now();
    const auto out = call(req, Event::self_test, 2s);
    if (!out.sandbox_enforced || out.fixture != caps.fixture || out.locality != caps.locality)
        throw std::runtime_error("Worker locality changed during self-test");
    const auto elapsed = static_cast<unsigned>((std::chrono::steady_clock::now() - start) / 1ms);
    lm::SelfTestReport report;
    if (!caps.fixture && !caps.llamacpp && !caps.onnxruntime) {
        report.outcome = lm::Outcome::Degraded;
        report.probes.push_back({lm::Probe::Health, report.outcome, elapsed,
                                 "No inference runtime compiled. Fixture protocol check only."});
        return report;
    }
    for (bool ok : {out.runtime_ok, out.grounded_json, out.missing_input_refused}) {
        const auto result = !ok ? lm::Outcome::Fail : elapsed > 2000 ? lm::Outcome::Degraded : lm::Outcome::Pass;
        report.outcome = std::max(report.outcome, result);
        report.probes.push_back({static_cast<lm::Probe>(report.probes.size()), result, elapsed, {}});
    }
    return report;
}

void Worker::installed_at(const fs::path& directory) {
    if (payload_.empty()) return;
    const auto path = (directory / payload_).u8string();
    model_.pack_path.assign(path.begin(), path.end());
}

void Worker::load(const fs::path& directory, const lm::Manifest& pack) {
    model_.op = Operation::load_model;
    model_.context_size = 8192;
    if (caps.fixture) model_.pack_path = "fixture";
    else {
        const bool score = pack.tier == lm::Tier::Tier1_OnnxMicro;
        if (score ? !caps.onnxruntime : !caps.llamacpp) throw std::runtime_error("Rebuild worker with the pack runtime");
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
            return;
        }
    }
    const auto loaded = call(model_, Event::loaded, 120s);
    caps.plan = loaded.plan;
    caps.kv_residency = loaded.kv_residency.empty() ? "resident" : loaded.kv_residency;
    caps.snapshot_bytes = loaded.snapshot_bytes;
    prefix_board_.clear();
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
        std::istringstream input(request.question);
        Request score = model_;
        score.features.clear();
        for (float value; input >> value;) score.features.push_back(value);
        if (!input.eof() || score.features.empty())
            throw std::runtime_error("Enter the model's space-separated FP32 features.");
        if (!*request.cancelled) {
            const auto out = call(score, Event::score, 2s);
            if (!*request.cancelled) emit("Model score " + std::to_string(out.score));
        }
        return false;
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
