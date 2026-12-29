// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/ai_copilot_controller.hpp"
#include "kr/local_ai_model_manager.hpp"

namespace kr::gui_ai {
std::filesystem::path sibling_worker();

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
    void installed_at(const std::filesystem::path&);
    void load(const std::filesystem::path&, const local_ai_manager::Manifest&);
    bool stream(const ai_copilot::InferenceRequest&, const std::string& board_hash,
                const std::function<void(std::string)>&);
    ai_worker_proto::Response caps;
private:
    ai_worker_proto::NativeWorkerClient client_;
    ai_worker_proto::Response call(ai_worker_proto::Request, ai_worker_proto::Event,
                                    std::chrono::milliseconds);
    ai_worker_proto::Request model_;
    std::filesystem::path payload_;
    std::string late_cancel_;
    unsigned sequence_ = 0;
    std::optional<ai_worker_proto::Response> read(std::chrono::milliseconds);
};
}
