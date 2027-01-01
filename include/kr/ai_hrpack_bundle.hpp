// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_hrpack {

struct Metadata {
    std::string pack_id, version, model_tier;
    std::vector<std::string> formats;
    std::string spdx_license, key_id;
    bool release_approved = false;
    bool item634_qualified = false;
    std::uint32_t chunk_size_bytes = 4 * 1024 * 1024;
};

struct File {
    std::string path;
    std::uint64_t size_bytes = 0;
    std::string sha256;
    std::vector<std::string> chunk_sha256;
};

// HRPK0001 | u32 little-endian JSON length | canonical manifest | 64 raw
// Ed25519 signature bytes | regular files in manifest order, without padding.
// Canonical JSON uses sorted keys, formats and relative ASCII paths, decimal
// integers, no whitespace and lowercase hex digests. Chunk indices start at 0
// in each file. Manifest limit 16 MiB, 200000 chunks, 1 byte to 64 MiB each.
// Sign the exact header and manifest, including key_id. Resolve key_id only
// against an independently trusted local keyring. No unsigned import mode.
using Sign = std::function<std::string(std::string_view key_id, std::string_view message)>;
using Verify = std::function<bool(std::string_view key_id, std::string_view message,
                                  std::string_view signature)>;
enum class SignatureStatus { Unchecked, Invalid, Verified };

struct Inspection {
    Metadata metadata;
    std::vector<File> files;
    std::uint64_t payload_bytes = 0;
    SignatureStatus signature = SignatureStatus::Unchecked;
    std::string label;
};

// Caller owns the source tree and destination parent exclusively during I/O.
// Output must be new. Failures throw, leaving existing installations untouched.
// Inspection checks framing and metadata only and never authorizes activation.
void create_hrpack(const std::filesystem::path& root, const std::filesystem::path& archive,
                   Metadata metadata, const Sign& sign);
Inspection inspect_hrpack(const std::filesystem::path& archive, const Verify& verify = {});
// Check a second import against its signed payload even if the installed copy exists.
void verify_hrpack_payload(const std::filesystem::path& archive, const Verify& verify);
Inspection extract_and_verify_hrpack(const std::filesystem::path& archive,
                                      const std::filesystem::path& destination,
                                      const Verify& verify, bool allow_experimental = false);

// The transfer plan covers the complete wire image, including the envelope.
// Supply it independently of the private, single-writer local checkpoint.
// Assembly is transport only. Always verify the signed pack before use.
struct TransferPlan {
    std::uint64_t size_bytes = 0;
    std::uint32_t chunk_size_bytes = 0;
    std::vector<std::string> chunk_sha256;
};
TransferPlan plan_transfer(const std::filesystem::path& archive, std::uint32_t chunk_size_bytes);

class ResumableTransferState {
public:
    // Opens a new transfer or resumes <destination>.part.json without reading
    // completed data. byte_offset is the first missing byte, even for holes.
    ResumableTransferState(const std::filesystem::path& destination, TransferPlan plan);
    ResumableTransferState(const ResumableTransferState&) = delete;
    ResumableTransferState& operator=(const ResumableTransferState&) = delete;
    const std::vector<bool>& completed_chunks() const { return completed_; }
    std::uint64_t byte_offset() const;
    // Bad bytes throw before writing. Already accepted chunks are skipped.
    // A successful return checkpoints the bitmap for a clean pause. The
    // checksum and modification time detect stale state in a trusted cache,
    // and do not substitute for signature verification during import.
    void accept_chunk(std::size_t index, std::string_view bytes);
    void finish();

private:
    std::filesystem::path destination_, partial_, checkpoint_;
    TransferPlan plan_;
    std::vector<bool> completed_;
    std::string plan_id_;
    std::optional<std::filesystem::file_time_type> stamp_;
    std::filesystem::file_time_type check_partial() const;
    std::string checkpoint_json() const;
};

struct Probe {
    std::string board, family, fact;
    bool numerical = false;
    bool should_refuse = false;
};

struct Observation {
    bool verified = false;
    bool numerical_correct = false;
    bool refused = false;
    std::size_t unsupported_claims = 0;
    double ttft_ms = 0;
    double tokens_per_sec = 0;
};
using Evaluate = std::function<Observation(const Metadata&, const Probe&)>;

struct Metrics {
    std::string pack_id, version;
    double verified_accuracy = 0, numerical_accuracy = 0, refusal_precision = 0;
    std::size_t unsupported_claims = 0;
    double median_ttft_ms = 0, median_tokens_per_sec = 0;
};

struct Comparison {
    Metrics a, b;
    std::size_t wins = 0, losses = 0, ties = 0;
    double p_value = 1;
    bool item634_pass = false;
    bool recommend_b = false;
    std::vector<std::string> reasons;
};

// One paired vote per family (board if family is empty), by verified fact
// count. Ties are excluded from the one-sided exact test. Require p <= 0.05
// and no safety regression. Ratios without observations are reported as zero.
Comparison compare_packs(const Metadata& a, const Metadata& b, std::span<const Probe> probes,
                         const Evaluate& evaluate);
std::string comparison_json(const Comparison& result);
std::string comparison_html(const Comparison& result);

}  // namespace kr::ai_hrpack
