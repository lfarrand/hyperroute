// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"
#include "kr/via_spans.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class HdiBuild { OnePlusN, TwoPlusN, ThreePlusN, AnyLayer };
enum class HdiOperation { CorePress, Press, Mechanical, Laser, CopperFill };

struct HdiStep {
    HdiOperation operation;
    int cycle;  // 0 is the core, each later press adds one layer on each face
    LayerSpan span;
    std::vector<std::size_t> requires_steps;
};

struct HdiLaminationGraph {
    std::vector<HdiStep> steps;  // topological order, dependencies index this vector
    int sequential_presses = 0;  // excludes core
    static HdiLaminationGraph build(int copper_layers, HdiBuild build);
    // Returns the drill step. KiCad also calls a buried mechanical via "blind".
    std::optional<std::size_t> drill_step(LayerSpan span, std::string_view type) const;
};

enum class HdiRevision { Ipc2226A, Ipc6012E, Ipc6012F };
enum class HdiClass { Class2, Class3 };
enum class HdiDiameter { Drilled, Finished };

// Screening choices for a named fabricator, never universal IPC acceptance limits.
// Zero or absent supplier limits leave the corresponding checks incomplete.
struct HdiProfile {
    std::string fabricator;
    HdiRevision revision = HdiRevision::Ipc6012F;
    HdiClass product_class = HdiClass::Class3;
    HdiDiameter diameter = HdiDiameter::Drilled;
    std::optional<double> max_aspect;  // otherwise 0.85 Class 2 / 0.75 Class 3
    int max_unqualified_stack = 1;
    double min_target_ring_um = 0;
    double min_capture_ring_um = 0;
    double min_wrap_um = 0;
    double min_cap_um = 0;
    double max_dimple_um = 0;
    double min_stagger_um = 0;
    double min_resin_percent = 0;
    int min_thermal_cycles = 0;
    int min_reflows = 0;
};

struct HdiPly {
    std::string glass_style;
    double resin_percent = 0;
    std::optional<bool> laser_compatible;
};

struct HdiViaProcess {
    std::optional<double> finished_um;
    std::optional<double> target_pad_um;
    std::optional<double> capture_pad_um;
    std::optional<double> wrap_um;
    std::optional<double> cap_um;
    std::optional<double> dimple_um;
    bool copper_filled = false;  // generic KiCad filling alone does not specify copper
};

struct HdiProcess {
    HdiBuild build = HdiBuild::OnePlusN;
    std::vector<HdiPly> plies;  // one per stackup dielectric sublayer in file order
    HdiViaProcess standard;
    std::map<std::size_t, HdiViaProcess> overrides;  // complete replacement by pcb.vias index
};

struct HdiBinding {
    std::string stackup_sha256, geometry_sha256, profile_sha256;
    std::string fabricator, revision;
    int product_class = 0;
    bool operator==(const HdiBinding&) const = default;
};

enum class HdiStatus { Missing, Pass, Fail, Expired };
enum class HdiTest { Ist, Hats, OmD, Microsection, Reflow };
struct HdiEvidence {
    HdiStatus status = HdiStatus::Missing;
    std::string report;
    int cycles = 0;
    int expires_day = 0;  // inclusive, UTC days since Unix epoch
};

// One signed coupon set. The caller supplies its trusted offline signature verifier.
struct HdiCouponLedger {
    HdiBinding binding;
    std::string coupon, signer, signature;
    std::map<HdiTest, HdiEvidence> tests;
    std::string signing_payload() const;
    std::string json() const;
    static HdiCouponLedger from_json(std::string_view text);  // throws invalid_argument on malformed input
};

using HdiVerify = std::function<bool(std::string_view signer, std::string_view payload,
                                     std::string_view signature)>;
struct HdiQualification {
    const HdiCouponLedger* ledger = nullptr;
    int as_of_day = 0;
    HdiVerify verify;
};

struct HdiFinding {
    std::string code;
    std::optional<std::size_t> via;  // absent for board-level findings
};
enum class HdiInterfaceKind { Stacked, Staggered, OnBuried };
struct HdiInterface {
    HdiInterfaceKind kind;
    std::size_t upper, lower;  // via indices in physical top-to-bottom order
    double pitch_um;
    int levels;  // contiguous laser levels at this interface
};

struct HdiAudit {
    HdiLaminationGraph graph;
    HdiBinding binding;
    // Index into graph.steps for each pcb.vias entry, absent for an impossible span.
    std::vector<std::optional<std::size_t>> drill_steps;
    std::vector<HdiFinding> findings;
    std::vector<HdiInterface> interfaces;
    HdiStatus evidence = HdiStatus::Missing;
    bool qualified() const { return findings.empty() && evidence == HdiStatus::Pass; }
};

class HdiReliabilityAuditor {
public:
    static HdiAudit audit(const KiCadPcb& pcb, const HdiProfile& profile,
                          const HdiProcess& process, const HdiQualification& qualification = {});
};

HdiAudit audit_pcb_hdi(const KiCadPcb& pcb, const HdiProfile& profile,
                       const HdiProcess& process, const HdiQualification& qualification = {});

}  // namespace kr
