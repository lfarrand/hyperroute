// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_hrvault {

enum class VaultStatus {
    Ok,
    Closed,
    OptInRequired,
    InvalidInput,
    IoError,
    CryptoError,
    Tampered,
    AuthFailed
};
enum class Kind { Project, GitFix, LabNote, GoldenBlock };

struct VaultScope {
    VaultStatus status = VaultStatus::Closed;
    std::size_t projects = 0, lessons = 0, golden_blocks = 0, records = 0;
};

// The host supplies a selected local source, never a directory to crawl. For
// GitFix use a one-file unified patch as the snippet, a full commit ID, the
// author date (YYYY-MM-DD or ISO timestamp) and the reason for the ECO.
// Golden blocks require evidence from a successful bring-up. Views are
// borrowed for index() only. The host must keep the source strings alive.
// Local uncommitted sources have an empty commit_sha, never a synthetic ID.
struct Source {
    Kind kind = Kind::Project;
    std::string_view project_id{}, file_path{}, commit_sha{}, snippet{};
    std::string_view tags{}, topology{}, rails{}, key_ics{}, footprints{};
    std::string_view author_date{}, rationale{}, verification{};
};

struct EcoChange {
    enum class Field { Net, Component, Value, Clearance };
    Field field = Field::Net;
    bool added = false;
    std::string value;
    bool operator==(const EcoChange&) const = default;
};

struct Preview {
    Kind kind = Kind::Project;
    std::string project_id, file_path, commit_sha, snippet;
    std::string tags, topology, rails, key_ics, footprints;
    std::string author_date, rationale, verification;
    std::vector<EcoChange> changes;
    double score = 0;
    static constexpr bool requires_explicit_preview_and_approval = true;
};

struct SearchResult {
    VaultStatus status = VaultStatus::Closed;
    std::vector<Preview> hits;
};

// Use a private local directory. Serialize calls to each handle. Successful
// mutations are already saved. Read and authenticate afresh on every operation. No cached
// plaintext, search terms or tombstones. The caller owns input and preview
// copies and must discard them on exclusion. Atomic replacement cannot erase
// old filesystem snapshots, backups, swap or storage device remappings.
class Vault {
  public:
    explicit Vault(std::filesystem::path file);
    ~Vault();
    Vault(const Vault&) = delete;
    Vault& operator=(const Vault&) = delete;

    // Fixed salt and nonce are ONLY for reproducing the empty test fixture.
    // All subsequent writes always draw a fresh nonce.
    using TestHeader = std::array<unsigned char, 28>;
    VaultStatus create(std::string_view passphrase, std::optional<TestHeader> empty_fixture = {});
    VaultStatus open(std::string_view passphrase);
    VaultStatus opt_in(std::string_view project_id);
    VaultStatus index(const Source& source);
    VaultStatus exclude_project(std::string_view project_id);
    VaultStatus wipe_vault();
    VaultScope scope() const;
    // BM25 over the first 32 distinct problem terms. Tags and topology count fourfold.
    SearchResult search(std::string_view problem, std::size_t limit = 10) const;

  private:
    std::filesystem::path file_;
    std::array<unsigned char, 32> key_{};
    std::array<unsigned char, 16> salt_{};
    VaultStatus state_ = VaultStatus::Closed;

    VaultStatus unlock(std::string_view passphrase, bool create, std::optional<TestHeader> fixture);
    template <class Action> VaultStatus access(bool write, Action action) const;
};

// The desktop host supplies independent evidence for the active model.
// A missing network audit is different from a verified zero.
enum class Signature { VerifiedPublisher, UnsignedLocal, SignatureInvalid, Tampered };
enum class Sandbox { AppContainer, Seatbelt, SeccompBwrap, Unsandboxed };
enum class Regression { Missing, Passed, Failed };
enum class TrustBadgeState { VerifiedGreen, CautionAmber, BlockedRed };

struct LocalAiTrustCard {
    std::string model_name, tier, sha256;
    Signature signature = Signature::UnsignedLocal;
    Sandbox sandbox = Sandbox::Unsandboxed;
    std::optional<std::uint64_t> verified_network_calls;
    VaultScope vault;
    Regression item634 = Regression::Missing;
    std::string check_date, check_sha;
    static constexpr std::string_view exclude_action = "exclude_project(project_id)";
    static constexpr std::string_view wipe_action = "wipe_vault()";

    bool network_violation() const;
    TrustBadgeState badge() const;
    std::string plain_english() const;
    std::string json() const;
};

} // namespace kr::ai_hrvault
