// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/zone_refill_preview.hpp"

#include <map>
#include <optional>

namespace kr {

// Board origin, X right, Y down. Lengths in nm, angles in millidegrees.
struct IdxPoint {
    int x = 0, y = 0;
    bool operator==(const IdxPoint&) const = default;
};

enum class IdxKind { Outline, Cutout, MountingHole, Component, Keepout, Keepin, HeightKeepout, Bend };
enum class IdxShape { Pose, Rect, Circle, Line, Arc, Polygon };

struct IdxItem {
    IdxKind kind = IdxKind::Component;
    IdxShape shape = IdxShape::Pose;
    std::vector<IdxPoint> points; // Pose origin, rectangle corners, centre and rim, or ordered vertices.
    int angle = 0, height = 0, drill = 0;
    bool back = false, locked = false;
    std::string source; // Digest of the original native object, including its electrical fields.
    bool operator==(const IdxItem&) const = default;
};
using IdxItems = std::map<std::string, IdxItem>;
enum class IdxDecision { Accept, Reject };
using IdxDecisions = std::map<std::string, IdxDecision>;

struct IdxEnclosure {
    IdxPoint low, high;
    int front_height = 0, back_height = 0;
};

struct IdxRevision {
    ZoneRefillInput files;
    int sequence = 1;
    IdxItems regions; // Local rectangular keepins, height limits and bend regions.
    std::optional<IdxEnclosure> enclosure;
};

enum class IdxType { Baseline, SendChanges, Response };
struct IdxMessage {
    IdxType type = IdxType::Baseline;
    std::string version = "4.0";
    std::string transaction, board_sha256, base_sha256, proposal_sha256;
    int sequence = 0;
    IdxItems items;
    IdxDecisions decisions;
};

std::string idx_json(const IdxMessage& message);
std::string idx_xml(const IdxMessage& message);
IdxMessage read_idx_json(std::string_view data);
IdxMessage read_idx_xml(std::string_view data);

IdxMessage idx_baseline(const IdxRevision& revision, std::string transaction, std::string version = "4.0");
// Supply changed items or a complete copy of the baseline items. Omission never means deletion.
IdxMessage idx_propose(const IdxMessage& base, std::string transaction, const IdxItems& proposed);

struct IdxChange {
    IdxItem base, proposed;
    std::optional<IdxItem> current;
    std::string conflict;
};
using IdxReview = std::map<std::string, IdxChange>;

// Keep the trusted common baseline. The current board can include independent electrical edits.
IdxReview idx_review(const IdxMessage& base, const IdxRevision& current, const IdxMessage& proposal);
struct IdxResult {
    IdxRevision staged;
    IdxMessage response;
};

// Each change needs a decision. An exception leaves all input bytes intact.
// The default runner uses KiCad 10.0.9 on private copies of the project.
IdxResult idx_stage(const IdxMessage& base, const IdxRevision& current, const IdxMessage& proposal,
                    const IdxDecisions& decisions, const ZoneRefillRunner& runner = kicad_zone_runner());
IdxRevision idx_apply_response(const IdxMessage& base, const IdxRevision& current,
                               const IdxMessage& proposal, const IdxMessage& response,
                               const ZoneRefillRunner& runner = kicad_zone_runner());

}  // namespace kr
