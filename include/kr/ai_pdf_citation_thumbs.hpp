// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_pdf {

enum class Kind { Page, Table, Pinout, ElectricalRow, LayoutFigure, Text };
// Points relative to the displayed crop box, top-left origin, Y down.
// The renderer rounds the near edges down and far edges up at 2 px/pt.
struct Box {
    double left, top, right, bottom;
    bool operator==(const Box&) const = default;
};
struct Anchor {
    std::filesystem::path relative_file;
    std::string pdf_sha256;
    int page_index; // zero based
    Kind kind;
    Box bbox_pt;
    std::string section_title, content_digest, content;
    bool operator==(const Anchor&) const = default;
};
struct Thumbnail {
    std::string diagnostic;
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba, png;
};

class Library {
  public:
    explicit Library(const std::filesystem::path& folder);
    const std::vector<Anchor>& anchors() const { return anchors_; }
    const std::vector<std::filesystem::path>& rejected() const { return rejected_; }
    // Persist the returned anchor in the chip. A query alone is not a pin.
    std::optional<Anchor> resolve(std::string_view query, std::optional<Kind> kind = {}) const;
    Thumbnail click(const Anchor& chip) const;

  private:
    std::filesystem::path root_;
    std::vector<Anchor> anchors_;
    std::vector<std::filesystem::path> rejected_;
};

} // namespace kr::ai_pdf
