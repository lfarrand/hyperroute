// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct KiCadPcb;
struct KiCadSExpr;
struct SchematicNetlist;
struct AntennaInstallation;

enum class AntennaKind { Unknown, Pcb, ChipSmt, CoaxLaunch, StampedPifa, Fpc, Lds, ExternalWire };
enum class AntennaPolarization { Unknown, Linear, RHCP, LHCP };
enum class AntennaGround { Unknown, Counterpoise, GroundUnder, GroundSlot };
enum class AntennaKeepout { Unknown, AllLayers, SelectedLayers, Drawing };
enum class AntennaState { Unknown, FreeSpace, InEnclosure, HandHeld, Head, HeadAndHand, Mounted };
enum class AntennaEvidenceKind { Unknown, Analytical, VnaMeasured, FullWaveEm, OtaChamber };

struct AntennaBand {
    std::string id;
    std::int64_t f_min_hz = 0, f_max_hz = 0;  // closed window, both edges required
    std::optional<double> max_s11_db, max_vswr;  // at least one
    std::optional<double> min_total_efficiency;  // fraction of incident power
    AntennaPolarization polarization = AntennaPolarization::Unknown;
    std::optional<double> max_axial_ratio_db;
    std::optional<std::string> mimo_group;
    std::optional<double> max_ecc;
};

struct AntennaHost {
    std::string id;  // assembly variant and pose
    AntennaState state = AntennaState::Unknown;
    std::string enclosure_sha256;  // explicit scene even for free space
    std::optional<std::string> cable_sha256;
};

struct AntennaTerminal {
    std::string ref, pin, net;
};

// Local coordinates relative to the feed, in micrometres.
struct AntennaVolume {
    std::int64_t x_min = 0, y_min = 0, z_min = 0, x_max = 0, y_max = 0, z_max = 0;
};

struct AntennaIntent {
    int schema_version = 1;
    std::string id;
    AntennaKind kind = AntennaKind::Unknown;
    std::string radiator_id, footprint_id;  // generated copper or exact assembly, and launch footprint
    std::string document, revision;
    std::int64_t model_min_hz = 0, model_max_hz = 0;
    AntennaTerminal feed, return_path;
    std::string reference_plane;
    double impedance_ohm = 0;
    std::vector<std::string> matching_sites;  // ordered from antenna to radio
    AntennaGround ground = AntennaGround::Unknown;
    AntennaKeepout keepout = AntennaKeepout::Unknown;
    AntennaVolume allowed_um;
    // Caller supplies hashes of the physical board (including fills, excluding
    // this metadata), stackup and populated feed including the reference plane.
    std::string board_sha256, stackup_sha256, feed_sha256;
    std::vector<AntennaBand> bands;
    std::vector<AntennaHost> hosts;
};

// Hash saved KiCad bytes, omitting only the antenna properties on footprints.
// Call again on the saved board after a refill or edit.
std::string antenna_board_sha256(std::string_view board);

// Closed schema. Invalid, incomplete or ambiguous inputs throw std::invalid_argument.
// Order of hosts and bands is immaterial. Order of matching sites is significant.
std::string format_antenna_intent_json(const AntennaIntent& intent);
AntennaIntent parse_antenna_intent_json(std::string_view json);

// Structured prompts may only select a unique reviewed record. Both paths
// verify the schematic and board before offering a reversible edit.
struct AntennaSelection {
    std::string id;
    bool rf_review_required = true;
};
AntennaIntent compile_antenna_prompt(const AntennaSelection& selection,
                                     const std::vector<AntennaIntent>& reviewed);

class AntennaPreview {
public:
    AntennaPreview(const AntennaIntent& current, const AntennaIntent& proposed,
                   const SchematicNetlist& schematic, const KiCadPcb& board);
    const AntennaIntent& proposed() const { return after_; }
    bool apply(AntennaIntent& current, bool rf_reviewed) const;
    bool undo(AntennaIntent& current) const;

private:
    AntennaIntent before_, after_;
};

// Reviewed, conservative whole-window bounds including uncertainty. A missing
// observable stays unknown. A network measurement supplies match only.
struct AntennaObservation {
    std::optional<double> s11_db, vswr, total_efficiency;
    std::optional<AntennaPolarization> polarization;
    std::optional<double> axial_ratio_db, ecc;
};

struct AntennaEvidence {
    std::string band_id, host_id;
    AntennaEvidenceKind kind = AntennaEvidenceKind::Unknown;
    AntennaObservation observed;
    std::string configuration_sha256, artifact_sha256, record_sha256;
};

class AntennaEvidenceLedger {
public:
    static constexpr int schema_version = 1;
    // Records are append-only. The artifact is hashed here, never taken from a prompt.
    void append(const AntennaIntent& intent, std::string band_id, std::string host_id,
                AntennaEvidenceKind kind, const AntennaObservation& observed, std::string_view artifact);
    const std::vector<AntennaEvidence>& records() const { return records_; }
    bool stale(std::size_t index, const AntennaIntent& current) const;
    // Covers only declared RF requirements. Predictions cannot certify hardware.
    bool certified(const AntennaIntent& current) const;
    std::string json() const;
    static AntennaEvidenceLedger from_json(std::string_view json);

private:
    friend AntennaInstallation read_antenna_property(const KiCadSExpr& owner);
    static AntennaEvidenceLedger restore(int version, std::vector<AntennaEvidence> records,
                                         const std::string& head);
    std::vector<AntennaEvidence> records_;
};

// A hidden property on a schematic symbol or PCB footprint. The ledger travels
// with the intent so reloading an edited design preserves stale history.
struct AntennaInstallation {
    AntennaIntent intent;
    AntennaEvidenceLedger ledger;
};
std::string format_antenna_property(const AntennaInstallation& installation, bool schematic);
AntennaInstallation read_antenna_property(const KiCadSExpr& owner);

}  // namespace kr
