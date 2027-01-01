// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/build_replay_callouts.hpp"
#include "kr/gui_document.hpp"

namespace kr::replay {

// Each record is one complete KiCad list. An empty source adds copper.
struct Record {
    std::string source, replacement;
};

struct NativeCallout {
    std::size_t number{};
    Kind kind{};
    Vec2 anchor_um;
    Box bounds_um;
    std::string layer, rationale, delta;
    std::vector<Record> records;
    std::string label() const;
};

struct NativeFrame {
    std::string pcb, board_sha256, timeline_sha256;
    std::optional<NativeCallout> callout;
    // The review canvas uses the same copper as the CPU check.
    std::vector<Shape> copper;
    Box bounds_um;
};

class NativeTimeline {
public:
    using Preview = std::shared_ptr<const NativeFrame>;
    NativeTimeline(std::string pcb, std::string project, std::string rules = {});
    std::size_t size() const { return frames_.size() - 1; }
    Preview scrub(std::size_t step) const;
    // Record a native writer result. Reject any change outside the decision.
    bool record(Kind, std::string rationale, const std::string& pcb);
    // Step numbers start at 1. The caller can change only the output records.
    bool revise(std::size_t step, const std::vector<std::string>& replacements);
    bool rebase(const GuiSnapshot&);
    const Conflicts& conflicts() const { return conflicts_; }
    bool ready() const { return size() && conflicts_.empty(); }
    bool commit(GuiDocument&, std::uint64_t elapsed_ms = 0) const;

private:
    struct Checked;
    using History = std::vector<std::shared_ptr<const Checked>>;
    std::string project_, rules_;
    History frames_;
    Conflicts conflicts_;
    void check(History&, std::string pcb, std::optional<NativeCallout>);
    bool rebuild(History, NativeCallout, const std::string* expected = nullptr);
};
} // namespace kr::replay
