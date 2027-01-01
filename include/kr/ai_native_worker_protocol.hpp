// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <chrono>
#include <cstdint>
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
                       prewarm_board, load_vision, infer_vision, evict_kv, restore_kv, engineering, yield_kv };
enum class Event { capabilities, loaded, token, done, score, self_test, shutdown, error,
                   token_delta, tool_start, tool_progress, tool_complete, cancelled };

struct NamedTensor {
    std::string name;
    std::vector<std::int64_t> shape;
    std::vector<float> data;
    bool operator==(const NamedTensor&) const = default;
};

struct Request {
    Operation op = Operation::probe_capabilities;
    std::string id, pack_path, sha256, draft_model_path, draft_sha256;
    std::string backend = "auto";
    int context_size = 4096, kv_slots = 1;
    std::string board_sha256, prompt, grammar;
    int max_tokens = 256;
    bool stream_events = false; // Use numbered deltas and one terminal event.
    // Only the host supplies the snapshot and optional replay frames.
    std::string snapshot;
    int max_steps = 6;
    std::vector<std::string> replay;
    std::vector<float> features;
    std::vector<NamedTensor> tensors;
    int speculative_k = 4; // zero selects target-only decoding
    std::string prefix_text;
    std::optional<std::uint64_t> gpu_budget_bytes;
    bool persist_prefix = false;
    bool prefix_reuse = false; // chat only, requires an explicit prewarm for the same board
    int slot_id = 0;
    std::string mmproj_path, expected_sha256, image_path, geometry_context;
    std::vector<float> roi_bounds_mm; // x_min, y_min, x_max, y_max
    int image_width = 0, image_height = 0;
    std::string rgba_hex;
    std::string kv_type = "f16", storage = "ram";
    std::optional<bool> flash_attn; // absent keeps runtime auto for FP16
    int n_cpu_moe = 0; // -1 sizes routed layers from verified GGUF metadata
    bool strict_fp32 = false, int8_qdq = false; // host attests a verified QDQ model
};

// Only constants enter the tokenizer with parse_special enabled. Slot zero
// holds the opening plus literal board data, never a question or reply.
template<class Append>
void chat_parts(std::string_view body, bool warming, bool warm, Append append) {
    if (!warm) append("<|im_start|>user\n", true);
    append(body, false);
    if (!warming) append("<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n", true);
}

// Strict single-field replies from the isolated loaded-model probes.
bool probe_answer(std::string_view json, std::string_view expected_net);

struct ModelPlan {
    std::string kv_type = "f16", flash_attn_mode = "auto";
    int n_cpu_moe = 0;
    std::uint64_t kv_bytes = 0, fp16_bytes = 0, cpu_expert_bytes = 0;
};

struct NpuInfo {
    bool detected = false;
    std::string vendor, ep, staged_path, precision_mode = "INT8_QDQ", fallback_reason;
};

// Only a present ComputeAccelerator or an ORT hardware NPU counts as hardware.
// The override is a trusted local installation directory, never a wire field.
bool is_xdna2(std::string_view compute_accelerator_id);
std::filesystem::path vitisai_override();
std::filesystem::path discover_vitisai(const std::filesystem::path& windows_apps,
                                      const std::filesystem::path& override_dir = {});
std::filesystem::path stage_vitisai(const std::filesystem::path& dll, const std::filesystem::path& private_cache);
NpuInfo npu_policy(bool xdna2, bool strict_fp32);

struct Response {
    Event event = Event::error;
    std::string id, error, token, backend, locality;
    std::string engineering_answer, snapshot_sha256;
    int sequence = 0;
    std::string tool, phase, arguments;
    bool sandbox_enforced = false, fixture = false, llamacpp = false, onnxruntime = false;
    std::vector<std::string> devices;
    bool chat_user = false, model_loaded = false;
    bool runtime_ok = false, grounded_json = false, missing_input_refused = false;
    bool kv_cache_hit = false, cancelled = false;
    int reused_tokens = 0, generated_tokens = 0;
    float score = 0;
    std::vector<float> scores;
    bool prewarmed = false, prewarm_cancelled = false, speculative_enabled = false, mtmd = false;
    bool speculative_fallback = false, restored_prefix = false;
    std::string token_ids_sha256;
    int speculative_draft_tokens = 0, speculative_accepted_tokens = 0;
    double speculative_acceptance_rate = 0, tokens_per_sec = 0;
    ModelPlan plan;
    NpuInfo npu;
    std::string recommended_tier, kv_residency;
    bool kv_quant_supported = false, moe_offload_supported = false;
    std::uint64_t snapshot_bytes = 0;
    // Device totals. Zero capacity means the driver has no reading.
    std::uint64_t vram_total_bytes = 0, vram_used_bytes = 0;
};

// One UTF-8 JSON object, without the line terminator. Invalid frames throw.
std::string encode(const Request&);
std::string encode(const Response&);
Request decode_request(std::string_view, std::string* request_id = nullptr,
                       bool* unknown_operation = nullptr);
Response decode_response(std::string_view);

class NativeWorkerClient {
  public:
    // Only the trusted host can select extra .hrpack files for Windows ACL repair.
    explicit NativeWorkerClient(const std::filesystem::path& executable, bool fixture = false,
                                bool chat_user = false, const std::vector<std::filesystem::path>& packs = {});
    ~NativeWorkerClient();
    NativeWorkerClient(const NativeWorkerClient&) = delete;
    NativeWorkerClient& operator=(const NativeWorkerClient&) = delete;

    void send(const Request&);
    void send_engineering(std::string id, std::string question, std::string snapshot,
                          int max_steps = 6, std::vector<std::string> replay = {});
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
