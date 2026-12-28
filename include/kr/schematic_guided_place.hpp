// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/gui_schematic_view.hpp"
#include "kr/placement_io.hpp"

#include <span>

namespace kr {

// Keep the document and the cross-probe view open for the duration of the operation.
// Each pin identifies a symbol on one sheet instance. The first selection sets the order.
class SchematicGuidedPlace {
public:
    using Pin = GuiCrossProbe::Pin;
    struct Entry {
        Pin symbol;
        std::size_t footprint;
    };
    enum class Problem { Absent, Ambiguous, Locked };
    struct Issue {
        Pin symbol;
        Problem problem;
    };
    struct Pose {
        double x_um, y_um, angle_deg;
        PlacementSide side;
    };
    struct Line {
        std::string net;
        Vec2 from_um, to_um;
    };
    struct Preview {
        Entry active;
        PlacementPart part;  // Reference, courtyards and pad shapes in board coordinates.
        std::vector<Line> lines;
    };
    enum class Result { Placed, Empty, Stale, Busy, Unchanged, Illegal, Disconnected, InvalidCopper, Error };

    SchematicGuidedPlace(GuiDocument& document, GuiCrossProbe& probe, std::span<const Pin> selection);
    SchematicGuidedPlace(const SchematicGuidedPlace&) = delete;
    SchematicGuidedPlace& operator=(const SchematicGuidedPlace&) = delete;

    std::span<const Entry> remaining() const { return std::span(queue_).subspan(next_); }
    const auto& issues() const { return issues_; }
    // Call this on pointer motion and after each drop. Use the same cursor for the next part.
    std::optional<Preview> preview(Pose cursor) const;
    Result drop(Pose cursor);
    const std::string& error() const { return error_; }
    bool undo();
    void cancel();

private:
    bool stale() const;
    void highlight();
    PlacementWriteResult move(Pose cursor) const;

    GuiDocument& document_;
    GuiCrossProbe& probe_;
    std::uint64_t revision_;
    std::shared_ptr<const GuiDesign> source_;
    PlacementBoard board_;
    std::vector<Entry> queue_;
    std::vector<Issue> issues_;
    std::size_t next_ = 0;
    std::string header_;
    std::string error_;
};

}  // namespace kr
