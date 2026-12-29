// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_worker_proto {

inline constexpr int protocol_version = 1;
inline constexpr std::size_t max_line = 1 << 20;

enum class Operation { probe_capabilities, load_model, infer_stream, cancel, onnx_score, self_test, shutdown,
                       prewarm_board, load_vision, infer_vision };
enum class Event { capabilities, loaded, token, done, score, self_test, shutdown, error };

struct Request {
    Operation op = Operation::probe_capabilities;
    std::string id, pack_path, sha256, draft_model_path, draft_sha256;
    std::string backend = "auto";
    int context_size = 4096, kv_slots = 1;
    std::string board_sha256, prompt, grammar;
    int max_tokens = 256;
    std::vector<float> features;
    int speculative_k = 4; // zero selects target-only decoding
    std::string prefix_text;
    int slot_id = 0;
    std::string mmproj_path, expected_sha256, image_path, geometry_context;
    std::vector<float> roi_bounds_mm; // x_min, y_min, x_max, y_max
    int image_width = 0, image_height = 0;
    std::string rgba_hex;
};

struct Response {
    Event event = Event::error;
    std::string id, error, token, backend, locality;
    bool sandbox_enforced = false, fixture = false, llamacpp = false, onnxruntime = false;
    std::vector<std::string> devices;
    bool runtime_ok = false, grounded_json = false, missing_input_refused = false;
    bool kv_cache_hit = false, cancelled = false;
    int reused_tokens = 0, generated_tokens = 0;
    float score = 0;
    bool prewarmed = false, prewarm_cancelled = false, speculative_enabled = false, mtmd = false;
    int speculative_draft_tokens = 0, speculative_accepted_tokens = 0;
    double speculative_acceptance_rate = 0, tokens_per_sec = 0;
};

// One UTF-8 JSON object, without the line terminator. Invalid frames throw.
std::string encode(const Request&);
std::string encode(const Response&);
Request decode_request(std::string_view, std::string* request_id = nullptr,
                       bool* unknown_operation = nullptr);
Response decode_response(std::string_view);

class NativeWorkerClient {
  public:
    explicit NativeWorkerClient(const std::filesystem::path& executable, bool fixture = false);
    ~NativeWorkerClient();
    NativeWorkerClient(const NativeWorkerClient&) = delete;
    NativeWorkerClient& operator=(const NativeWorkerClient&) = delete;

    void send(const Request&);
    void send_line(std::string_view);
    // One reader. A timeout preserves any partial frame. EOF and I/O failures throw.
    std::optional<Response> read(std::chrono::milliseconds timeout);
    // Stop any stream, drain replies and reap. Return false on timeout or failure.
    bool shutdown(std::chrono::milliseconds timeout = std::chrono::seconds(5));

  private:
    struct Process;
    std::unique_ptr<Process> child_;
};
} // namespace kr::ai_worker_proto
