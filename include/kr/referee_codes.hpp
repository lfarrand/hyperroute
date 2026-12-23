// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Stable refusal codes of the input board referee and the zone comparator.

namespace kr {

enum class RefereeCode {
    CopperLayerCount,
    ComponentMissing,
    ComponentExtra,
    DuplicateReference,
    PadMissing,
    PadExtra,
    FootprintMirrored,
    PadPoseMismatch,
    PadShape,
    PadSize,
    PadCornerRadius,
    PadDrill,
    PadPlating,
    PadLayers,
    CourtyardDeleted,
    CourtyardShrunk,
    CourtyardOverlap,
    LockedPartMoved,
    AssemblySideViolation,
    OutlineChanged,
    CutoutChanged,
    NetPartitionChanged,
    EcoInvalid,
    ZoneSemanticDrift,
};

constexpr const char* referee_code_name(RefereeCode code) {
    switch (code) {
        case RefereeCode::CopperLayerCount: return "referee.copper_layer_count";
        case RefereeCode::ComponentMissing: return "referee.component_missing";
        case RefereeCode::ComponentExtra: return "referee.component_extra";
        case RefereeCode::DuplicateReference: return "referee.duplicate_reference";
        case RefereeCode::PadMissing: return "referee.pad_missing";
        case RefereeCode::PadExtra: return "referee.pad_extra";
        case RefereeCode::FootprintMirrored: return "referee.footprint_mirrored";
        case RefereeCode::PadPoseMismatch: return "referee.pad_pose_mismatch";
        case RefereeCode::PadShape: return "referee.pad_shape";
        case RefereeCode::PadSize: return "referee.pad_size";
        case RefereeCode::PadCornerRadius: return "referee.pad_corner_radius";
        case RefereeCode::PadDrill: return "referee.pad_drill";
        case RefereeCode::PadPlating: return "referee.pad_plating";
        case RefereeCode::PadLayers: return "referee.pad_layers";
        case RefereeCode::CourtyardDeleted: return "referee.courtyard_deleted";
        case RefereeCode::CourtyardShrunk: return "referee.courtyard_shrunk";
        case RefereeCode::CourtyardOverlap: return "referee.courtyard_overlap";
        case RefereeCode::LockedPartMoved: return "referee.locked_part_moved";
        case RefereeCode::AssemblySideViolation: return "referee.assembly_side_violation";
        case RefereeCode::OutlineChanged: return "referee.outline_changed";
        case RefereeCode::CutoutChanged: return "referee.cutout_changed";
        case RefereeCode::NetPartitionChanged: return "referee.net_partition_changed";
        case RefereeCode::EcoInvalid: return "referee.eco_invalid";
        case RefereeCode::ZoneSemanticDrift: return "referee.zone_semantic_drift";
    }
    return "referee.copper_layer_count";
}

inline constexpr const char* kRefCodeCopperLayerCount = referee_code_name(RefereeCode::CopperLayerCount);
inline constexpr const char* kRefCodeComponentMissing = referee_code_name(RefereeCode::ComponentMissing);
inline constexpr const char* kRefCodeComponentExtra = referee_code_name(RefereeCode::ComponentExtra);
inline constexpr const char* kRefCodeDuplicateReference = referee_code_name(RefereeCode::DuplicateReference);
inline constexpr const char* kRefCodePadMissing = referee_code_name(RefereeCode::PadMissing);
inline constexpr const char* kRefCodePadExtra = referee_code_name(RefereeCode::PadExtra);
inline constexpr const char* kRefCodeFootprintMirrored = referee_code_name(RefereeCode::FootprintMirrored);
inline constexpr const char* kRefCodePadPoseMismatch = referee_code_name(RefereeCode::PadPoseMismatch);
inline constexpr const char* kRefCodePadShape = referee_code_name(RefereeCode::PadShape);
inline constexpr const char* kRefCodePadSize = referee_code_name(RefereeCode::PadSize);
inline constexpr const char* kRefCodePadCornerRadius = referee_code_name(RefereeCode::PadCornerRadius);
inline constexpr const char* kRefCodePadDrill = referee_code_name(RefereeCode::PadDrill);
inline constexpr const char* kRefCodePadPlating = referee_code_name(RefereeCode::PadPlating);
inline constexpr const char* kRefCodePadLayers = referee_code_name(RefereeCode::PadLayers);
inline constexpr const char* kRefCodeCourtyardDeleted = referee_code_name(RefereeCode::CourtyardDeleted);
inline constexpr const char* kRefCodeCourtyardShrunk = referee_code_name(RefereeCode::CourtyardShrunk);
inline constexpr const char* kRefCodeCourtyardOverlap = referee_code_name(RefereeCode::CourtyardOverlap);
inline constexpr const char* kRefCodeLockedPartMoved = referee_code_name(RefereeCode::LockedPartMoved);
inline constexpr const char* kRefCodeAssemblySideViolation = referee_code_name(RefereeCode::AssemblySideViolation);
inline constexpr const char* kRefCodeOutlineChanged = referee_code_name(RefereeCode::OutlineChanged);
inline constexpr const char* kRefCodeCutoutChanged = referee_code_name(RefereeCode::CutoutChanged);
inline constexpr const char* kRefCodeNetPartitionChanged = referee_code_name(RefereeCode::NetPartitionChanged);
inline constexpr const char* kRefCodeEcoInvalid = referee_code_name(RefereeCode::EcoInvalid);
inline constexpr const char* kRefCodeZoneSemanticDrift = referee_code_name(RefereeCode::ZoneSemanticDrift);

}  // namespace kr
