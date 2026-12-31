// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/native_pdf_datasheet.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::gui_ai {

enum class PersistTarget { Intent, Vault };
enum class InputUnit { Ohm, Ampere, Dimensionless };
struct MissingInput {
    std::string field_id, target_entity;
    InputUnit unit;
    double valid_min, valid_max; // Inclusive, in base units.
    bool accepts_datasheet_pdf;
    PersistTarget persist_target;
};
struct Abstention {
    std::string explanation;
    std::vector<MissingInput> missing_inputs;
};
struct ConfirmedFact {
    std::string field_id, target_entity;
    InputUnit unit;
    double value;
    std::int64_t timestamp; // UTC Unix seconds supplied by the host.
    std::string provenance;
    bool operator==(const ConfirmedFact&) const = default;
};
enum class CheckState { Abstained, Verified, Failed };

class QuickFillCard {
public:
    using Verify = std::function<bool(const std::vector<ConfirmedFact>&)>;
    explicit QuickFillCard(Abstention);
    const Abstention& request() const { return request_; }
    CheckState state() const { return state_; }
    const std::optional<ConfirmedFact>& pending(std::size_t row) const { return rows_.at(row); }
    // Invalid edits clear that row, so Confirm can never reuse a stale value.
    bool enter(std::size_t row, std::string_view text);
    bool bind_pdf(std::size_t row, const pdf_datasheet::Extraction&, std::size_t span);
    // True means published. A genuine electrical failure still records the
    // confirmed inputs. Publication errors propagate without running Verify.
    bool confirm(const std::filesystem::path& directory, std::int64_t timestamp, const Verify&);
    // Newest first. Existing non-card JSON members belong to other tools.
    static std::vector<ConfirmedFact> read(const std::filesystem::path& directory, PersistTarget);

private:
    Abstention request_;
    std::vector<std::optional<ConfirmedFact>> rows_;
    CheckState state_ = CheckState::Abstained;
};

} // namespace kr::gui_ai
