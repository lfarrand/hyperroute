// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/engine_activity.hpp"

#include <algorithm>
#include <cmath>

#include "kr/copper_density.hpp"
#include "strict_json.hpp"

namespace kr::activity {

static_assert(std::atomic<unsigned>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);

Chip status_chip(const Activity& activity) noexcept {
    switch (activity.phase) {
    case Phase::routing: return {"Routing", 0x0072b2, activity.workers};
    case Phase::placement: return {"Placement", 0x009e73, activity.workers};
    case Phase::negotiation: return {"Negotiation", 0xe69f00, activity.workers};
    case Phase::parallel_workers: return {"Parallel workers", 0xcc79a7, activity.workers};
    }
    return {};
}

bool Channel::try_publish(std::span<const Activity> regions) noexcept {
    auto& next = slots_[writer_];
    if (stopped_.load() || regions.size() > next.regions.size()) return false;
    for (const auto& a : regions) {
        const auto& r = a.region;
        if (!std::isfinite(r.left) || !std::isfinite(r.right) || !std::isfinite(r.top) ||
            !std::isfinite(r.bottom) || r.left > r.right || r.top > r.bottom || status_chip(a).label.empty())
            return false;
    }
    next.job = job_;
    next.count = static_cast<unsigned>(regions.size());
    std::copy(regions.begin(), regions.end(), next.regions.begin());
    // Each exchange returns exclusive use of one slot. If a frame is still
    // pending, reuse its slot. The engine never touches the display slot.
    writer_ = middle_.exchange(writer_ | pending, std::memory_order_acq_rel) & ~pending;
    return true;
}

Snapshot Channel::display(Job current) noexcept {
    if (current != job_ || stopped_.load()) return {};
    if (middle_.load(std::memory_order_relaxed) & pending)
        reader_ = middle_.exchange(reader_, std::memory_order_acq_rel) & ~pending;
    return slots_[reader_];
}

bool DensityResult::zoom(std::uint64_t current, Location& pcb, Location& other) const noexcept {
    if (current != target.revision) return false;
    pcb = other = target;
    return true;
}

DensityLookup density_cell(const CopperDensity& audit, std::uint64_t revision, std::uint64_t current,
                           std::string_view layer, int column, int row) {
    if (revision != current) return {{}, "The board revision changed."};
    if (!audit.issue.empty()) return {{}, audit.issue};
    if (column < 0 || column >= audit.columns || row < 0 || row >= audit.rows)
        return {{}, "The cell is outside the grid."};
    const auto it = std::find_if(audit.layers.begin(), audit.layers.end(),
                                 [layer](const DensityLayer& l) { return l.name == layer; });
    if (it == audit.layers.end()) return {{}, "The audit has no data for this layer."};
    const auto size = static_cast<std::uint64_t>(audit.columns) * audit.rows;
    if (audit.board_mm2.size() != size || it->cells.size() != size)
        return {{}, "The density grid is incomplete."};
    const auto index = static_cast<std::size_t>(row) * audit.columns + column;
    const auto area = audit.board_mm2[index];
    if (!std::isfinite(area) || area <= 0) return {{}, "The cell has no measured board area."};
    const auto& cell = it->cells[index];
    constexpr double pitch = CopperDensity::pitch_um;
    const double x = audit.x_um + column * pitch, y = audit.y_um + row * pitch;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(cell.fraction) ||
        cell.fraction < 0 || cell.fraction > 1)
        return {{}, "The cell data are invalid."};
    return {DensityResult{{revision, {x, y, x + pitch, y + pitch}}, it->name, column, row, area,
                          cell.fraction, cell.outside, cell.pair_outside}, {}};
}

namespace {

std::string field_name(Field field) {
    switch (field) {
    case Field::pads: return "pad_count";
    case Field::vias: return "via_count";
    case Field::tracks: return "track_count";
    case Field::arcs: return "arc_count";
    }
    return {};
}

bool plain(std::string_view value, std::size_t limit) {
    return !value.empty() && value.size() <= limit && value.front() != ' ' && value.back() != ' ' &&
           std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c != 127; });
}

using Json = detail::JsonValue;

bool matches(const Json& value, std::string_view expected) {
    return value.kind == Json::Kind::String && value.str_val == expected;
}

}  // namespace

std::vector<std::string> Inspector::query(const Selection& selected, std::uint64_t current,
                                          std::string_view project) {
    pending_.reset();
    source_.reset();
    const bool ref = selected.subject == Subject::footprint;
    if (!plain(project, 4096) || selected.revision != current || selected.manifest.size() != 64 ||
        selected.manifest.find_first_not_of("0123456789abcdef") != std::string::npos ||
        !plain(selected.name, 128) || (!ref && selected.subject != Subject::net) ||
        (ref && selected.field != Field::pads) || field_name(selected.field).empty())
        return {};
    pending_ = selected;
    return {"-B", "tools/design_query_mcp.py", "--project=" + std::string(project), "read_pcb",
            (ref ? "--ref=" : "--net=") + selected.name, "--limit", "16"};
}

bool Inspector::accept(const Selection& current, std::string_view json) {
    source_.reset();
    if (!pending_ || *pending_ != current) return false;
    pending_.reset();
    Json root;
    std::string error;
    if (json.size() > 65536 || !detail::StrictJsonParser(json).parse(root, error)) return false;
    auto& result = root.obj_val;
    const bool ref = current.subject == Subject::footprint;
    if (!matches(result["schema"], "hyperroute-design-query") || result["schema_version"].int_val != 1 ||
        !matches(result["operation"], "read_pcb") || !matches(result["status"], "ok") ||
        !matches(result["mode"], ref ? "ref" : "net") ||
        !matches(result["input_manifest_sha256"], current.manifest))
        return false;
    auto* row = &result;
    if (ref) {
        auto& footprints = result["footprints"].arr_val;
        if (footprints.size() != 1) return false;
        row = &footprints.front().obj_val;
        if (!matches((*row)["ref"], current.name)) return false;
    } else if (!matches(result["net"], current.name) || !matches(result["resolved_from"], current.name)) {
        return false;
    }
    const auto field = field_name(current.field);
    const auto& count = (*row)[field];
    if (!count.is_int || count.int_val < 0) return false;
    source_ = current;
    answer_ = (ref ? "ref=" : "net=") + current.name + "\n" + field + "=" + std::to_string(count.int_val);
    return true;
}

std::optional<std::string> Inspector::answer(const Selection& current) const {
    if (source_ != current) return std::nullopt;
    return answer_;
}

std::optional<ServicePreview> Inspector::preview(const Selection& current, const Profile& profile) const {
    if (!enabled_ || source_ != current || !plain(profile.url, 512) || !plain(profile.model, 128) ||
        profile.url.find_first_of(" @?#\\") != std::string::npos)
        return std::nullopt;
    if (profile.local) {
        if (!profile.url.starts_with("http://127.0.0.1:") && !profile.url.starts_with("http://[::1]:"))
            return std::nullopt;
    } else if (!profile.url.starts_with("https://")) {
        return std::nullopt;
    }
    return ServicePreview{current.revision, profile, answer_};
}

bool Inspector::submit(const Selection& current, const Profile& profile, const ServicePreview& shown,
                       ServiceGuard& guard) const {
    const auto request = preview(current, profile);
    return request && *request == shown && guard.request(request->destination, request->message);
}

}  // namespace kr::activity
