// SPDX-License-Identifier: AGPL-3.0-or-later
#include "gui_ai_worker.hpp"
#include "kr/ai_flm_npu_provider.hpp"
#include "kr/ai_gpu_arbiter.hpp"
#include "kr/input_sha256.hpp"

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

Badges setup_badges(bool failed, bool verified, bool qualified, bool isolated) {
    if (failed) return {"Setup failed. Local chat is off.", "System isolation is not confirmed."};
    return {verified && qualified && isolated ? "Pack verified. Local chat is ready." : "Local chat is off.",
            isolated ? "System isolation is active." : "System isolation is not confirmed."};
}

ai_autopilot::Hardware detected_devices(ai_moe::Hardware memory, const Response* caps, bool flm_verified) {
    ai_autopilot::Hardware machine{memory};
    if (!caps || !caps->sandbox_enforced || caps->fixture) return machine;
    const auto has = [&](const char* name) {
        return std::find(caps->devices.begin(), caps->devices.end(), name) != caps->devices.end();
    };
    machine.metal = has("metal");
    machine.vulkan = has("vulkan");
    if (caps->vram_total_bytes) {
        machine.memory.vram_total_gb = static_cast<double>(caps->vram_total_bytes) / 1e9;
        machine.memory.vram_3d_reserve_gb = machine.memory.vram_total_gb * .2;
    }
    machine.xdna2 = caps->npu.detected && caps->npu.vendor == "AMD";
    if (machine.xdna2) {
        try {
            ai_flm::Provider provider({});
            machine.flm_trusted = flm_verified;
        } catch (const std::exception&) { machine.flm_trusted = false; }
    }
    return machine;
}

std::function<void()> reserve_foreground(const std::vector<std::string>& args) {
    using enum ai_gpu::Workload;
    auto workload = Autoroute;
    for (const auto& arg : args) {
        if (arg.starts_with("--studio-")) workload = StudioGpuRender;
        if (arg.starts_with("--em3d") || arg.starts_with("--fdtd") || arg.starts_with("--spice"))
            workload = Em3dSpiceSweep;
    }
    auto claim = ai_gpu::shared_device().revoke(workload);
    return [claim] { ai_gpu::shared_device().drain(); };
}

void Worker::clear_prefix() {
    warm_ = false;
    prefix_board_.clear();
    prefix_text_.clear();
}

std::future<bool> Worker::project_open(ai_copilot::Board board, std::stop_token cancel, std::string prefix) {
    const auto required = std::max<std::uint64_t>(1, caps.plan.kv_bytes);
    return ai_gpu::shared_device().project_open([this, board = std::move(board), prefix = std::move(prefix)](std::stop_token stop) {
        Request req;
        req.op = Operation::prewarm_board;
        req.board_sha256 = board->board_sha256;
        req.prefix_text = prefix.empty() ? ai_copilot::pack_context(*board, {}).board_prefix : prefix;
        const auto admission = ai_gpu::shared_device().admission(ai_gpu::Workload::AiBackgroundPrewarm);
        if (admission.paused) return false;
        req.gpu_budget_bytes = admission.gpu_budget_bytes;
        req.persist_prefix = true;
        auto flag = std::make_shared<std::atomic_bool>(false);
        std::stop_callback interrupt(stop, [flag] { *flag = true; });
        std::unique_lock lock(session_);
        if (!client_ || stop.stop_requested() || (!caps.fixture && !chat_ready())) return false;
        clear_prefix();
        try {
            auto done = receive(req, {0, {}, {}, flag, {}}, {});
            if (done.prewarmed && !stop.stop_requested()) {
                prefix_board_ = req.board_sha256;
                prefix_text_ = req.prefix_text;
                warm_ = true;
                // Release the transport for questions while the prefix is resident.
                std::condition_variable_any revoke;
                revoke.wait(lock, stop, [] { return false; });
            }
            // This acknowledgement precedes foreground spawn. Never save here.
            clear_prefix();
            Request release;
            release.op = Operation::yield_kv;
            call(release, Event::done, 5s);
        } catch (...) {
            clear_prefix();
            if (stop.stop_requested()) {
                failed_ = true;
                client_.reset();
            }
            throw;
        }
        return false;
    }, required, cancel);
}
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
    auto out = client_->read(timeout);
    // A cancel sent after the child emitted done has one additional response.
    // Consume only that exact ID, without renewing the caller's deadline.
    if (out && !late_cancel_.empty() && out->id == late_cancel_ &&
        out->event == Event::error && out->error == "not_active") {
        late_cancel_.clear();
        out = client_->read(std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
    }
    return out;
}

Response Worker::call(Request req, Event expected, std::chrono::milliseconds timeout) {
    if (!client_) throw std::runtime_error("Worker unavailable. Reload the local pack.");
    req.id = std::to_string(++sequence_);
    client_->send(req);
    auto out = read(timeout);
    if (!out || out->id != req.id) throw std::runtime_error("Local worker timed out or lost synchronization");
    if (out->event != expected) throw std::runtime_error("Local worker: " + out->error);
    return *out;
}

Worker::Worker(const fs::path& path, bool fixture) : client_(std::in_place, path, fixture, true) {
    caps = call({}, Event::capabilities, 3s);
    if (!caps.chat_user) throw std::runtime_error("Worker does not support trusted chat framing");
    if (!caps.sandbox_enforced || caps.fixture != fixture || caps.locality != "100% LOCAL · ZERO NETWORK")
        throw std::runtime_error("Worker isolation could not be verified");
    if (fixture) load({}, {});
}

lm::SelfTestReport Worker::test() {
    std::lock_guard guard(session_);
    qualified_ = false;
    if (failed_) throw std::runtime_error("Worker unavailable. Reload the local pack.");
    Request req;
    req.op = Operation::self_test;
    clear_prefix();
    const auto start = std::chrono::steady_clock::now();
    const auto out = call(req, Event::self_test, 30s);
    if (!out.sandbox_enforced || !out.chat_user || out.fixture != caps.fixture || out.locality != caps.locality) {
        failed_ = true;
        throw std::runtime_error("Worker locality or framing changed during self-test");
    }
    const auto elapsed = static_cast<unsigned>((std::chrono::steady_clock::now() - start) / 1ms);
    lm::SelfTestReport report;
    const bool runtime = !caps.fixture && caps.llamacpp && out.runtime_ok;
    const bool pack = runtime && loaded_ && out.model_loaded && !score_only();
    auto add = [&](lm::Probe probe, bool passed, std::string reason) {
        const auto status = passed ? lm::Outcome::Pass : pack ? lm::Outcome::Fail : lm::Outcome::Degraded;
        report.outcome = std::max(report.outcome, status);
        report.probes.push_back({probe, status, elapsed, passed ? "" : std::move(reason)});
    };
    add(lm::Probe::Health, pack && approved_, caps.fixture ? "Fixture only. Chat disabled." :
        !runtime ? "No inference runtime for chat." : !pack ? "No loaded chat model." : "Pack not qualified.");
    add(lm::Probe::Grounding, pack && out.grounded_json, pack ? "Wrong known answer." : "Not run.");
    add(lm::Probe::Refusal, pack && out.missing_input_refused, pack ? "Missing fact guessed." : "Not run.");
    qualified_ = report.outcome == lm::Outcome::Pass;
    return report;
}

bool is_projector(const std::string& path) {
    const auto file = path.substr(path.find_last_of('/') + 1);
    return file == "mmproj.gguf" || (file.starts_with("mmproj-") && file.ends_with(".gguf"));
}

VisionPack Worker::vision(const fs::path& executable, const fs::path& scratch) const {
    if (!chat_ready() || !caps.mtmd || projector_path_.empty()) return {};
    Request projector;
    projector.op = Operation::load_vision;
    projector.mmproj_path = projector_path_;
    projector.expected_sha256 = projector_hash_;
    return {executable, scratch, model_, projector};
}

ai_vlm::VisionStream VisionPack::open(const std::atomic_bool& cancel) const try {
    if (cancel || executable.empty() || scratch.empty()) return {};
    // Use a separate session. Loading a projector must never block the
    // chat lock, replace the text cache or consume another stream's reply.
    auto client = std::make_shared<NativeWorkerClient>(executable);
    auto exchange = [&](Request request, Event expected) {
        request.id = "setup";
        client->send(request);
        const auto until = std::chrono::steady_clock::now() + 120s;
        while (!cancel && std::chrono::steady_clock::now() < until) {
            const auto response = client->read(20ms);
            if (!response) continue;
            if (response->id != request.id || response->event != expected) break;
            return *response;
        }
        throw std::runtime_error("Vision setup failed");
    };
    const auto caps = exchange({}, Event::capabilities);
    if (!caps.sandbox_enforced || caps.fixture || !caps.mtmd || !caps.llamacpp) return {};
    exchange(model, Event::loaded);
    exchange(projector, Event::loaded);
    return {"inspect", scratch, [client](const Request& r) { client->send(r); },
            [client](auto timeout) { return client->read(timeout); }};
} catch (const std::exception&) {
    return {};
}

ModelFiles model_files(const lm::Manifest& pack) {
    ModelFiles files;
    const bool score = pack.tier == lm::Tier::Tier1_OnnxMicro;
    const auto pair = !score && pack.approved() && std::ranges::count_if(pack.files,
        [](const auto& file) { return file.path.ends_with(".gguf") && !is_projector(file.path); }) == 2;
    for (const auto& file : pack.files) {
        if (!file.path.ends_with(score ? ".onnx" : ".gguf")) continue;
        if (!score && is_projector(file.path)) continue;
        auto& entry = pair && file.path == "draft.gguf" ? files.draft : files.target;
        if (!entry.path.empty()) throw std::runtime_error("Ambiguous model payload");
        entry = file;
    }
    if (files.target.path.empty()) throw std::runtime_error("No matching model payload");
    return files;
}

void ModelFiles::bind(Request& model, const fs::path& directory) const {
    const auto path = [&](const lm::PackFile& file) {
        if (file.path.empty()) return std::string{};
        const auto full = (directory / std::u8string(file.path.begin(), file.path.end())).u8string();
        return std::string(full.begin(), full.end());
    };
    model.pack_path = path(target);
    model.sha256 = target.sha256;
    model.draft_model_path = path(draft);
    model.draft_sha256 = draft.sha256;
}

void Worker::installed_at(const fs::path& directory) {
    if (!projector_.empty()) {
        const auto path = (directory / projector_).u8string();
        projector_path_.assign(path.begin(), path.end());
    }
    if (!files_.target.path.empty()) files_.bind(model_, directory);
}

void Worker::load(const fs::path& directory, const lm::Manifest& pack,
                  std::optional<ai_autopilot::Preset> preset) {
    if (preset && preset->backend == ai_autopilot::Backend::FastFlowLM)
        throw std::runtime_error("Use the verified AMD provider for this pack.");
    loaded_ = false;
    files_ = {};
    projector_.clear();
    projector_path_.clear();
    projector_hash_.clear();
    model_ = {};
    if (preset) {
        using enum ai_autopilot::Backend;
        model_.backend = preset->backend == Metal ? "metal" : preset->backend == Vulkan ? "vulkan" : "cpu";
        model_.n_cpu_moe = preset->cpu_expert_layers;
    }
    approved_ = !caps.fixture && pack.approved();
    qualified_ = false;
    model_.op = Operation::load_model;
    model_.context_size = 8192;
    model_.gpu_budget_bytes = ai_gpu::shared_device().admission(ai_gpu::Workload::AiInteractiveQuery).gpu_budget_bytes;
    if (caps.fixture) model_.pack_path = "fixture";
    else {
        const bool score = pack.tier == lm::Tier::Tier1_OnnxMicro;
        if (score ? !caps.onnxruntime : !caps.llamacpp) throw std::runtime_error("Rebuild worker with the pack runtime");
        if (!score) {
            for (const auto& file : pack.files) {
                if (!file.path.ends_with(".gguf") || !is_projector(file.path)) continue;
                if (!projector_.empty()) throw std::runtime_error("Ambiguous projector payload");
                projector_ = fs::path(std::u8string(file.path.begin(), file.path.end()));
                projector_hash_ = file.sha256;
            }
        }
        files_ = model_files(pack);
        installed_at(directory);
        if (score) {
            model_.op = Operation::onnx_score;
            model_.features = {0, 0};
            call(model_, Event::score, 2s);
            return;
        }
    }
    const auto loaded = call(model_, Event::loaded, model_.draft_model_path.empty() ? 120s : 10min);
    if (loaded.plan.kv_type != model_.kv_type)
        throw std::runtime_error("The worker did not use the selected memory setting.");
    loaded_ = !caps.fixture;
    caps.plan = loaded.plan;
    caps.kv_residency = loaded.kv_residency.empty() ? "resident" : loaded.kv_residency;
    caps.snapshot_bytes = loaded.snapshot_bytes;
    clear_prefix();
}

Response Worker::apply_plan(std::string kv_type, std::optional<bool> flash_attn, int n_cpu_moe) {
    if (kv_type != "f16" && kv_type != "q8_0")
        throw std::invalid_argument("This memory setting can give incorrect answers. Select standard precision.");
    std::unique_lock guard(session_, std::try_to_lock);
    if (!guard) throw std::runtime_error("Local worker is busy.");
    qualified_ = false;
    model_.kv_type = std::move(kv_type);
    model_.flash_attn = flash_attn;
    model_.n_cpu_moe = std::max(0, n_cpu_moe);
    if (!model_.pack_path.empty() && model_.op == Operation::load_model) {
        const auto loaded = call(model_, Event::loaded, model_.draft_model_path.empty() ? 120s : 10min);
        if (loaded.plan.kv_type != model_.kv_type)
            throw std::runtime_error("The worker did not use the selected memory setting.");
        caps.plan = loaded.plan;
        caps.kv_residency = loaded.kv_residency.empty() ? "resident" : loaded.kv_residency;
        caps.snapshot_bytes = loaded.snapshot_bytes;
        clear_prefix();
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
    std::unique_lock guard(session_, std::try_to_lock);
    if (!guard) throw std::runtime_error("Local worker is busy.");
    if (!supports_kv_offload() || board_hash.empty() || prefix_text.empty())
        throw std::runtime_error("Board prefix prewarming unavailable.");
    Request req;
    req.op = Operation::prewarm_board;
    req.board_sha256 = board_hash;
    req.prefix_text = prefix_text;
    req.persist_prefix = true;
    req.slot_id = 0;
    const auto out = call(req, Event::done, 30s);
    if (out.prewarmed) {
        prefix_board_ = board_hash;
        prefix_text_ = prefix_text;
        warm_ = true;
        caps.kv_residency = "resident";
        caps.snapshot_bytes = 0;
    }
    return out;
}

Response Worker::evict_kv(const std::string& storage) {
    std::unique_lock guard(session_, std::try_to_lock);
    if (!guard) throw std::runtime_error("Local worker is busy.");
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
    std::unique_lock guard(session_, std::try_to_lock);
    if (!guard) throw std::runtime_error("Local worker is busy.");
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
    std::lock_guard guard(session_);
    if (*request.cancelled) return false;
    if (!client_ || (!caps.fixture && !chat_ready()) || score_only())
        throw std::runtime_error("Chat unavailable. Load a qualified text pack and run its probes.");
    started_ = std::chrono::steady_clock::now();
    {
        std::lock_guard lock(metrics_);
        gauges_ = {};
    }
    const auto& prefix = request.context.board_prefix;
    const bool cache = !hash.empty() && !prefix.empty();
    if (cache && (prefix_board_ != hash || prefix_text_ != prefix)) {
        clear_prefix();
        Request warm;
        warm.op = Operation::prewarm_board;
        warm.board_sha256 = hash;
        warm.prefix_text = prefix;
        warm.persist_prefix = true;
        const auto done = receive(warm, request, {});
        if (*request.cancelled) return false;
        if (!done.prewarmed) throw std::runtime_error("Board prefix was not retained.");
        prefix_board_ = hash;
        prefix_text_ = prefix;
        warm_ = true;
        caps.kv_residency = "resident";
        caps.snapshot_bytes = 0;
    }
    Request req;
    req.op = Operation::infer_stream;
    req.board_sha256 = hash;
    req.prefix_reuse = cache;
    req.prompt = request.context.selection_focus + "\n" + request.question;
    if (!cache) {
        clear_prefix();
        req.prompt = prefix + "\n" + req.prompt;
    }
    if (*request.cancelled) return false;
    req.stream_events = true;
    const auto done = receive(req, request, [&](const Response& delta) { emit(delta.token); });
    if (!done.prewarmed || done.cancelled || *request.cancelled) clear_prefix();
    return done.kv_cache_hit;
}

Response Worker::engineering(const ai_copilot::InferenceRequest& request, Request req, const EventSink& emit) {
    std::lock_guard guard(session_);
    if (*request.cancelled || !client_) throw std::runtime_error("Board check stopped");
    req.op = Operation::engineering;
    req.stream_events = true;
    req.board_sha256 = input_sha256(req.snapshot);
    if (req.replay.empty()) clear_prefix();
    return receive(std::move(req), request, emit);
}

Response Worker::receive(Request req, const ai_copilot::InferenceRequest& request, const EventSink& emit) {
    req.id = std::to_string(++sequence_);
    // Reject an oversized snapshot before the first write. Keep the session usable.
    const auto frame = encode(req);
    Response out;
    try {
        client_->send_line(frame);
        out = drain(req, request, emit);
    } catch (...) {
        clear_prefix();
        failed_ = true;
        client_.reset(); // Reap a lost or unsynchronized child off the GUI thread.
        throw;
    }
    if (out.event == Event::error) {
        clear_prefix();
        throw std::runtime_error("Local inference: " + out.error);
    }
    return out;
}

Response Worker::drain(const Request& req, const ai_copilot::InferenceRequest& request,
                       const EventSink& emit) {
    int sequence = 0;
    std::optional<Response> tool;
    bool running = false;
    bool cancelling = false;
    int events = 0;
    auto deadline = std::chrono::steady_clock::now() + 90s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (*request.cancelled && !cancelling) {
            Request cancel;
            cancel.op = Operation::cancel;
            cancel.id = req.id;
            client_->send(cancel);
            cancelling = true;
            deadline = std::chrono::steady_clock::now() + 2s;
        }
        auto out = read(1ms);
        if (!out) continue;
        if (cancelling && !out->cancelled && (out->event == Event::done || out->event == Event::error))
            late_cancel_ = req.id;
        if (out->id != req.id || (req.stream_events && out->sequence != ++sequence))
            throw std::runtime_error("Worker stream ID or sequence mismatch");
        if (out->event == Event::cancelled && !cancelling)
            throw std::runtime_error("Unexpected cancellation");
        if (out->event == Event::error || out->event == Event::cancelled) return *out;
        if (out->event == Event::done) {
            if (req.op == Operation::engineering && out->snapshot_sha256 != req.board_sha256)
                throw std::runtime_error("Wrong engineering snapshot");
            return *out;
        }
        if (req.op == Operation::engineering) {
            if (out->snapshot_sha256 != req.board_sha256) throw std::runtime_error("Stale tool output");
            if (!tool && out->event == Event::tool_start) {
                tool = *out;
                running = false;
            } else if (tool && out->tool == tool->tool &&
                       (out->phase == tool->phase || (out->tool == "run_drc_copy" && !running &&
                        out->phase == "computing_ghost_diff")) &&
                       out->arguments == tool->arguments &&
                       out->event == (running ? Event::tool_complete : Event::tool_progress)) {
                if (running) tool.reset();
                running = true;
            } else throw std::runtime_error("Invalid tool sequence");
        } else if (out->event != Event::token_delta || req.op != Operation::infer_stream)
            throw std::runtime_error("Unexpected worker event");
        if (cancelling || *request.cancelled) continue;
        if (out->event == Event::token_delta) {
            const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
            ++events;
            std::lock_guard lock(metrics_);
            if (events == 1) gauges_.first_token_ms = elapsed * 1000;
            if (elapsed > 0) gauges_.tokens_per_second = std::max(events, out->generated_tokens) / elapsed;
            gauges_.vram_bytes = out->vram_used_bytes;
            gauges_.vram_total_bytes = out->vram_total_bytes;
        }
        if (emit) emit(*out);
    }
    throw std::runtime_error("Worker stream timed out. Reload the local pack.");
}
}
