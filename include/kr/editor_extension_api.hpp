// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"

#include <chrono>
#include <functional>
#include <set>
#include <string_view>
#include <variant>

namespace kr {

enum class ExtensionCapability {
    READ_SELECTION, READ_NETLIST, READ_BOARD_GEOMETRY, PROPOSE_SILKSCREEN_EDIT,
    PROPOSE_COPPER_EDIT, PROPOSE_COMPONENT_MOVE, PROPOSE_PROPERTY_EDIT
};

struct ExtensionManifest {
    std::string extension_id, version;
    int schema_version = 1;
    std::string entrypoint_sha256;
    std::set<ExtensionCapability> requested_capabilities;

    // Pin this canonical digest in trusted editor settings at approval time.
    std::string sha256() const;
};

struct ExtensionPolicy {
    std::string manifest_sha256;
    std::set<ExtensionCapability> user_approved_policy;
    std::set<std::string> locked_nets;
    // Required working envelope in board coordinates.
    int left_um = 0, top_um = 0, right_um = 0, bottom_um = 0;
    std::size_t max_operations = 64, max_payload_bytes = 65536, max_steps = 256;
    std::chrono::milliseconds timeout{2000};
};

struct MovePart { std::string ref; int x_um, y_um; };
struct RotatePart { std::string ref; int angle_deg; };
struct MoveRefdesText { std::string ref; int local_x_um, local_y_um; };
struct AddVia { std::string net; int x_um, y_um, diameter_um, drill_um; };
struct ResizeTrack { std::string uuid; int width_um; };
struct SetComponentProperty { std::string ref, key, value; };
struct AlignPartsGrid { std::vector<std::string> refs; int grid_um; };

using EditorOperation = std::variant<MovePart, RotatePart, MoveRefdesText, AddVia,
                                     ResizeTrack, SetComponentProperty, AlignPartsGrid>;
struct UndoableActionProposal {
    std::string baseline_sha256;
    std::vector<EditorOperation> operations;
};

struct ExtensionPreview {
    UndoableActionProposal proposal;
    std::string board, result_sha256;
};

struct ExtensionAuditEntry {
    std::string action, manifest_sha256, before_sha256, after_sha256;
};

// One approved action on one open document, called on the document owner thread.
// A proposal only previews. Apply requires the reviewed output digest. Failures
// throw and never accept a command. Recreate the host when policy changes.
class EditorExtensionHost {
public:
    using Selection = std::set<std::string>;  // selected component references
    using Verifier = std::function<bool(const GuiDesign&, const KiCadPcb&)>;
    using TestAction = std::function<std::string(std::string_view)>;

    EditorExtensionHost(GuiDocument&, ExtensionManifest, ExtensionPolicy, Verifier = {});
    // Supply a canonical, absolute path from trusted editor settings. On Linux
    // and macOS stdout and stderr together must fit max_payload_bytes.
    ExtensionPreview propose(const std::filesystem::path& approved_executable, const Selection&);
    // Trusted test code only. Never load a plugin into the editor process.
    ExtensionPreview propose_for_test(std::string_view image, const Selection&, const TestAction&);

    std::string apply(std::string_view reviewed_sha256);
    std::string undo();
    std::string redo();
    const std::vector<ExtensionAuditEntry>& audit() const { return audit_; }

private:
    ExtensionPreview preview(const Selection&, const TestAction&);
    std::string history(bool forward);
    GuiDocument& doc_;
    ExtensionManifest manifest_;
    ExtensionPolicy policy_;
    std::set<ExtensionCapability> grants_;
    Verifier verify_;
    std::optional<GuiCommand> pending_;
    std::string baseline_, result_;
    std::uint64_t history_revision_ = 0;
    std::string undo_hash_, redo_hash_;
    bool applied_ = false;
    std::vector<ExtensionAuditEntry> audit_;
};

}  // namespace kr
