// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/ai_copilot_controller.hpp"
#include "kr/local_ai_model_manager.hpp"

namespace kr::gui_ai {
std::filesystem::path sibling_worker();
// Resolve a trusted local installed worker binary. Rejects relative paths, UNC/network
// paths, symlinks, and missing executables; never consults PATH or environment overrides.
std::filesystem::path resolve_trusted_worker(const std::filesystem::path& explicit_path = {},
                                             const std::filesystem::path& app_dir_override = {});
std::string format_npu_summary(const ai_worker_proto::Response& caps);

struct TrustedKeyStore {
    static local_ai_manager::VerifyEd25519 load(const std::filesystem::path&);
};

// One ordered NDJSON session per model. Never replace the current session until
// the manager has verified the payload and committed the active pointer.
class Worker {
public:
    Worker(const std::filesystem::path&, bool fixture);
    local_ai_manager::SelfTestReport test();
    bool score_only() const { return model_.op == ai_worker_proto::Operation::onnx_score; }
    bool is_fixture() const { return caps.fixture; }
    bool model_loaded() const { return loaded_; }
    bool pack_approved() const { return approved_; }
    bool chat_ready() const { return chat_qualified_; }
    bool scorer_ready() const {
        return !caps.fixture && caps.sandbox_enforced && caps.onnxruntime && (scorer_loaded_ || caps.scorer_ready);
    }
    bool vision_ready() const {
        return !caps.fixture && caps.sandbox_enforced && caps.mtmd && (vision_loaded_ || caps.vision_ready);
    }
    bool has_self_test() const { return has_self_test_; }
    const ai_worker_proto::Response& last_self_test() const { return last_self_test_; }
    const std::string& load_error() const { return load_error_; }
    bool supports_plan() const { return caps.kv_quant_supported || caps.moe_offload_supported; }
    bool supports_kv_offload() const { return caps.fixture || caps.llamacpp; }
    bool has_warm_prefix() const { return !prefix_board_.empty(); }
    bool kv_evicted() const { return caps.kv_residency == "ram" || caps.kv_residency == "nvme"; }
    void installed_at(const std::filesystem::path&);
    void load(const std::filesystem::path&, const local_ai_manager::Manifest&);
    ai_worker_proto::Response apply_plan(std::string kv_type, std::optional<bool> flash_attn, int n_cpu_moe);
    ai_worker_proto::Response prewarm_board(const std::string& board_hash, const std::string& prefix_text);
    ai_worker_proto::Response evict_kv(const std::string& storage = "ram");
    ai_worker_proto::Response restore_kv();
    bool stream(const ai_copilot::InferenceRequest&, const std::string& board_hash,
                const std::function<void(std::string)>&);
    ai_worker_proto::Response caps;
private:
    ai_worker_proto::NativeWorkerClient client_;
    ai_worker_proto::Response call(ai_worker_proto::Request, ai_worker_proto::Event,
                                    std::chrono::milliseconds);
    ai_worker_proto::Request model_;
    std::filesystem::path payload_;
    std::string prefix_board_;
    std::string late_cancel_;
    std::string load_error_;
    ai_worker_proto::Response last_self_test_;
    bool loaded_ = false, scorer_loaded_ = false, vision_loaded_ = false;
    bool approved_ = false, chat_qualified_ = false, has_self_test_ = false;
    unsigned sequence_ = 0;
    std::optional<ai_worker_proto::Response> read(std::chrono::milliseconds);
};
}
