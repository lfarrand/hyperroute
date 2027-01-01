// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/ai_copilot_controller.hpp"
#include "kr/local_ai_model_manager.hpp"
#include "kr/ai_visual_lasso.hpp"
#include <mutex>
#include "kr/ai_autopilot_setup.hpp"
#include <future>
#include <stop_token>

namespace kr::gui_ai {
std::filesystem::path sibling_worker();
ai_autopilot::Hardware detected_devices(ai_moe::Hardware memory, const ai_worker_proto::Response* caps,
                                       bool flm_verified);
struct Badges {
    const char* chat;
    const char* isolation;
};
Badges setup_badges(bool failed, bool verified, bool qualified, bool isolated);
std::function<void()> reserve_foreground(const std::vector<std::string>& args);
std::string format_npu_summary(const ai_worker_proto::Response& caps);

// Resolve only entries from a manifest that the manager has verified.
struct ModelFiles {
    local_ai_manager::PackFile target, draft;
    void bind(ai_worker_proto::Request&, const std::filesystem::path&) const;
};
ModelFiles model_files(const local_ai_manager::Manifest&);

struct TrustedKeyStore {
    static local_ai_manager::VerifyEd25519 load(const std::filesystem::path&);
};

// Only the signed file list can select the projector and the model.
struct VisionPack {
    std::filesystem::path executable, scratch;
    ai_worker_proto::Request model, projector;
    ai_vlm::VisionStream open(const std::atomic_bool& cancel) const;
};

bool is_projector(const std::string& path);

using EventSink = std::function<void(const ai_worker_proto::Response&)>;
// One ordered NDJSON session per model. Never replace the current session until
// the manager has verified the payload and committed the active pointer.
class Worker {
public:
    Worker(const std::filesystem::path&, bool fixture);
    local_ai_manager::SelfTestReport test();
    bool isolated() const { return caps.sandbox_enforced && !caps.fixture && !failed_; }
    bool chat_ready() const { return qualified_ && isolated(); }
    ai_autopilot::Gauges gauges() const {
        std::lock_guard lock(metrics_);
        return gauges_;
    }
    bool loaded() const { return loaded_; }
    bool score_only() const { return model_.op == ai_worker_proto::Operation::onnx_score; }
    bool supports_plan() const { return caps.kv_quant_supported || caps.moe_offload_supported; }
    bool supports_kv_offload() const { return caps.fixture || caps.llamacpp; }
    bool has_warm_prefix() const { return warm_; }
    // The caller keeps this worker alive until the returned future is ready.
    std::future<bool> project_open(ai_copilot::Board board, std::stop_token, std::string prefix = {});
    bool kv_evicted() const { return caps.kv_residency == "ram" || caps.kv_residency == "nvme"; }
    VisionPack vision(const std::filesystem::path& executable, const std::filesystem::path& scratch) const;
    void installed_at(const std::filesystem::path&);
    void load(const std::filesystem::path&, const local_ai_manager::Manifest&,
              std::optional<ai_autopilot::Preset> preset = {});
    ai_worker_proto::Response apply_plan(std::string kv_type, std::optional<bool> flash_attn, int n_cpu_moe);
    ai_worker_proto::Response prewarm_board(const std::string& board_hash, const std::string& prefix_text);
    ai_worker_proto::Response evict_kv(const std::string& storage = "ram");
    ai_worker_proto::Response restore_kv();
    bool stream(const ai_copilot::InferenceRequest&, const std::string& board_hash,
                const std::function<void(std::string)>&);
    ai_worker_proto::Response engineering(const ai_copilot::InferenceRequest&, ai_worker_proto::Request,
                                           const EventSink&);
    ai_worker_proto::Response caps;
private:
    void clear_prefix();
    std::mutex session_;
    mutable std::mutex metrics_;
    ai_autopilot::Gauges gauges_;
    std::chrono::steady_clock::time_point started_;
    std::optional<ai_worker_proto::NativeWorkerClient> client_;
    std::atomic_bool qualified_{false}, failed_{false}, warm_{false};
    bool loaded_ = false, approved_ = false;
    ai_worker_proto::Response drain(const ai_worker_proto::Request&, const ai_copilot::InferenceRequest&,
                                    const EventSink&);
    ai_worker_proto::Response receive(ai_worker_proto::Request, const ai_copilot::InferenceRequest&,
                                      const EventSink&);
    ai_worker_proto::Response call(ai_worker_proto::Request, ai_worker_proto::Event,
                                    std::chrono::milliseconds);
    ai_worker_proto::Request model_;
    ModelFiles files_;
    std::filesystem::path projector_;
    std::string projector_hash_, projector_path_;
    std::string prefix_board_, prefix_text_;
    std::string late_cancel_;
    unsigned sequence_ = 0;
    std::optional<ai_worker_proto::Response> read(std::chrono::milliseconds);
};
}
