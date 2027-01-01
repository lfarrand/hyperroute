// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_hazard_explorer.hpp"
#include "kr/finding_order.hpp"

#include <string_view>

namespace kr {
struct GuiDesign;
struct ZFinding;
struct CanvasContact;
struct SiFinding;
namespace dfx { struct Finding; }
namespace dfsc { struct Assessment; }
namespace edrc { struct Finding; }
namespace si_canvas { struct Segment; enum class Field; }
}

namespace kr::hazard {

// The caller supplies the rule deck and the complete local evidence in Revision.
// Use the actual witness for checks which report only object names.
struct Reports {
    FindingOrder audit;
    void add(const dfx::Finding& hit, std::string net);
    void add(const dfsc::Assessment& result, Domain domain, const FindingRecord& witness);
    void add(const edrc::Finding& hit, FindingRecord witness);
    void add(const ZFinding& hit);
    void add(const CanvasContact& hit, double limit_mm);
    void add(const SiFinding& hit);
    void add(const si_canvas::Segment& span, si_canvas::Field field, std::string net,
             double limit, std::string unit);
    void append_to(Revision& revision) const;

private:
    std::vector<std::pair<Domain, FindingRecord>> records_;
};

struct Witness {
    Diagram diagram;
    Box footprint;
    std::string layer;
    std::vector<std::string> copper;
    bool located, arrow;
};

class Cockpit {
public:
    void load(Revision revision);
    Witness witness(const std::string& id) const;
    const Copper& copper(const std::string& id) const { return copper_.at(id); }
    const Diff& changes() const { return changes_; }
    const auto& fixed() const { return fixed_; }
    Explorer& review() { return explorer_; }
    const Explorer& review() const { return explorer_; }

private:
    Explorer explorer_;
    Diff changes_;
    std::map<std::string, Copper> copper_;
    std::map<std::string, Finding> fixed_;
};

// Inspect immutable, accepted document bytes. Never reopen a file from disk.
Revision inspect(const GuiDesign& design, std::string revision, unsigned workers = 1);
// Attach a complete supplementary report for this board. Reject stale input.
void attach(Revision& revision, std::string_view json, std::string_view board_sha256);

} // namespace kr::hazard
