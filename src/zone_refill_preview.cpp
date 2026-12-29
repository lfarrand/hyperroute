// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_refill_preview.hpp"

#include "board_shapes.hpp"
#include "gui_runner.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/zone_fill_check.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <stdexcept>
#include <thread>

namespace kr {
namespace {

namespace fs = std::filesystem;
using Json = detail::JsonValue;
using Kind = Json::Kind;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

struct Scratch {
    fs::path dir;
    Scratch() {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("kr-zone-" + std::to_string(rd()) + "-" + std::to_string(rd()));
        require(fs::create_directory(dir), "Cannot make a private folder for the refill.");
#ifndef _WIN32
        fs::permissions(dir, fs::perms::owner_all);
#endif
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void write_copy(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << data;
    out.close();
}

std::string read_copy(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    return {std::istreambuf_iterator<char>(in), {}};
}

const Json& member(const Json& value, const char* key, Kind kind) {
    auto it = value.obj_val.find(key);
    require(it != value.obj_val.end() && it->second.kind == kind, std::string("Invalid KiCad report field: ") + key);
    return it->second;
}

// Match the objects as well as the type. A different open can have the same count.
std::string finding(const Json& entry) {
    auto severity = member(entry, "severity", Kind::String).str_val;
    require(severity == "error" || severity == "warning", "Unknown KiCad severity.");
    std::vector<std::string> objects;
    for (const auto& item : member(entry, "items", Kind::Array).arr_val) {
        const auto& pos = member(item, "pos", Kind::Object);
        auto id = member(item, "description", Kind::String).str_val;
        if (item.obj_val.contains("uuid")) id += " " + member(item, "uuid", Kind::String).str_val;
        objects.push_back(id + " at " + std::to_string(member(pos, "x", Kind::Number).num_val) +
                          "," + std::to_string(member(pos, "y", Kind::Number).num_val));
    }
    std::sort(objects.begin(), objects.end());
    std::string result = severity + " " + member(entry, "type", Kind::String).str_val;
    for (const auto& object : objects) result += " | " + object;
    return result;
}

// Use the limits of the native plan check (item 365). A full list can hide more faults.
void read_drc(const std::string& text, ZoneFillView& view) {
    Json report;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(report, error)) throw std::runtime_error(error);
    const auto& version = member(report, "kicad_version", Kind::String).str_val;
    require(version == "10.0.9" || version.starts_with("10.0.9-") || version.starts_with("10.0.9+"),
            "The refill needs KiCad 10.0.9.");
    require(member(report, "coordinate_units", Kind::String).str_val == "mm", "Use mm in the KiCad report.");
    for (const auto& check : member(report, "ignored_checks", Kind::Array).arr_val) {
        const auto& key = member(check, "key", Kind::String).str_val;
        require(key != "unconnected_items" && key != "starved_thermal" && key != "clearance" &&
                    key != "shorting_items", "KiCad did not check " + key + ".");
    }
    const auto& opens = member(report, "unconnected_items", Kind::Array).arr_val;
    require(opens.size() < 499, "The list of open connections can be incomplete.");
    for (const auto& open : opens) {
        require(member(open, "items", Kind::Array).arr_val.size() >= 2, "An open connection has no endpoints.");
        view.opens.insert(finding(open));
    }
    std::map<std::string, int> counts;
    for (const auto& v : member(report, "violations", Kind::Array).arr_val) {
        require(++counts[member(v, "type", Kind::String).str_val] < 199, "The list of violations can be incomplete.");
        view.violations.insert(finding(v));
    }
}

bool copper(const KiCadZone& z) {
    return !z.is_keepout && std::any_of(z.layers.begin(), z.layers.end(),
                                       [](const auto& layer) { return layer.ends_with(".Cu"); });
}

bool thermal(const KiCadPad& pad, const KiCadZone& zone) {
    if (pad.zone_connect && *pad.zone_connect >= 0) return *pad.zone_connect == 1;
    return zone.connect_pads_mode == "thermal" ||
           (zone.connect_pads_mode == "thru_hole_only" && pad.pad_type == "thru_hole");
}

// Count each pad contact once per zone and layer. The outline gives no credit.
void describe(const KiCadPcb& board, ZoneFillView& view) {
    const auto pads = detail::exact_pad_geometry(board);
    for (const auto& zone : board.zones) {
        if (!copper(zone)) continue;
        for (const auto& poly : zone.filled_polygons) {
            view.polygons.push_back(poly);
            const auto shape = Shape::polygon(poly.pts_um);
            for (const auto& [pad, geometry] : pads) {
                if (pad->net_name.empty() || pad->net_name != zone.net_name || !pad->on_layer(poly.layer) ||
                    !thermal(*pad, zone)) continue;
                require(!geometry.unverified, "Cannot check the thermal contact on " + pad->footprint_ref + ".");
                if (std::any_of(geometry.shapes.begin(), geometry.shapes.end(),
                                [&](const auto& part) { return shapes_connect(shape, part); }))
                    view.thermal_contacts.insert(zone.uuid + " " + poly.layer + " " + pad->footprint_ref +
                                                 "." + pad->pad_number + " " + pad->uuid);
            }
        }
    }
}

// KiCad can change the file format and sort the zones. Copy only the fill flag and polygons.
std::string fill_zone(const KiCadPcb& saved, const KiCadZone& zone, const KiCadPcb& fresh,
                      const KiCadZone& replacement) {
    const auto& old = saved.root.items.at(zone.top_level_index);
    const auto& node = fresh.root.items.at(replacement.top_level_index);
    const auto polygons = node.find_all("filled_polygon");
    require(!polygons.empty() && polygons.size() == replacement.filled_polygons.size(),
            "The refill has missing or invalid polygons.");
    std::string text = saved.raw_text.substr(zone.byte_start, zone.byte_end - zone.byte_start - 1);
    for (auto it = old.items.rbegin(); it != old.items.rend(); ++it) {
        if (it->head() == "filled_polygon" || it->head() == "fill_segments")
            text.erase(it->byte_start - zone.byte_start, it->byte_end - it->byte_start);
        if (it->head() == "fill") {
            const auto offset = it->items.front().byte_end - zone.byte_start;
            if (it->size() > 1 && !it->items[1].is_list)
                text.replace(offset, it->items[1].byte_end - zone.byte_start - offset, " yes");
            else
                text.insert(offset, " yes");
        }
    }
    if (!old.find("fill")) text += " (fill yes)";
    for (const auto* poly : polygons) {
        const auto* layer = poly->find("layer");
        require(layer && layer->size() == 2 && zone.on_layer(layer->atom_at(1)), "The fill is on the wrong layer.");
        text += " " + fresh.raw_text.substr(poly->byte_start, poly->byte_end - poly->byte_start);
    }
    return text + ")";
}

KiCadPcb copy_fills(const KiCadPcb& saved, const KiCadPcb& fresh) {
    std::map<std::string, const KiCadZone*> zones;
    for (const auto& zone : fresh.zones)
        if (copper(zone))
            require(!zone.uuid.empty() && zones.emplace(zone.uuid, &zone).second, "Invalid zone UUID.");
    KiCadEditSet edits;
    for (const auto& zone : saved.zones) {
        if (!copper(zone)) continue;
        auto it = zones.find(zone.uuid);
        require(it != zones.end() && it->second->net_name == zone.net_name && it->second->priority == zone.priority,
                "The refill does not match the saved zone.");
        edits.replace_top_level_raw.emplace_back(zone.top_level_index, fill_zone(saved, zone, fresh, *it->second));
        zones.erase(it);
    }
    require(zones.empty() && !edits.replace_top_level_raw.empty(), "The set of copper zones is incorrect.");
    return read_kicad_pcb(saved.write_with_edits(edits));
}

// Use nm and ignore the order in which KiCad writes the polygons.
struct FillKey {
    std::string layer;
    bool island;
    std::vector<exact::Point> vertices;
    auto operator<=>(const FillKey&) const = default;
};

auto geometry_by_zone(const ZoneFillView& view) {
    std::map<std::string, std::multiset<FillKey>> zones;
    for (const auto& poly : view.polygons) {
        FillKey key{poly.layer, poly.is_island, {}};
        for (const auto& pt : poly.pts_um)
            key.vertices.push_back({std::llround(pt.x * 1000), std::llround(pt.y * 1000)});
        zones[poly.zone_uuid].insert(std::move(key));
    }
    return zones;
}

void compare(const ZoneFillView& before, const ZoneFillView& after, std::set<std::string>& changed,
             std::vector<std::string>& faults) {
    auto added = [&](const auto& a, const auto& b) {
        std::set_difference(b.begin(), b.end(), a.begin(), a.end(), std::back_inserter(faults));
    };
    added(before.opens, after.opens);
    added(before.violations, after.violations);
    for (const auto& contact : before.thermal_contacts)
        if (!after.thermal_contacts.contains(contact)) faults.push_back("Lost thermal contact " + contact);
    const auto saved = geometry_by_zone(before);
    for (const auto& [id, polygons] : geometry_by_zone(after)) {
        auto old = saved.find(id);
        if (old != saved.end() && old->second == polygons) continue;
        changed.insert(id);
        for (const auto& poly : polygons)
            if (poly.island && (old == saved.end() || !old->second.contains(poly)))
                faults.push_back("Island " + id + " " + poly.layer);
    }
}

}  // namespace

ZoneFillView check_saved_board(const ZoneRefillInput& input, const ZoneRefillRunner& runner) {
    const auto checked = runner(input, ZoneCheck::Saved, {});
    require(checked.board == input.board, "The board changed during the DRC check.");
    ZoneFillView view;
    read_drc(checked.drc_json, view);
    return view;
}

ZoneRefillRunner kicad_zone_runner(std::string executable) {
    return [program = std::move(executable)](ZoneRefillInput input, ZoneCheck mode, std::stop_token token) {
        Scratch scratch;
        const auto pcb = scratch.dir / "copy.kicad_pcb";
        write_copy(pcb, input.board);
        if (!input.project.empty()) write_copy(scratch.dir / "copy.kicad_pro", input.project);
        if (!input.rules.empty()) write_copy(scratch.dir / "copy.kicad_dru", input.rules);
        const auto utf8 = [](const fs::path& path) {
            const auto text = path.u8string();
            return std::string(text.begin(), text.end());
        };
        const auto report = scratch.dir / "report.json";
        std::vector<std::string> args{"pcb", "drc", "--format", "json", "--units", "mm", "--severity-all",
                                      "--output", utf8(report)};
        if (mode == ZoneCheck::Refill) args.insert(args.end(), {"--refill-zones", "--save-board"});
        args.push_back(utf8(pcb));
        GuiProcessRunner process;
        const bool started = process.start(program, args, utf8(scratch.dir));
        require(started, process.snapshot().status_detail);
        const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(5);
        while (process.is_running()) {
            if (token.stop_requested() || std::chrono::steady_clock::now() >= end) {
                process.stop();
                throw std::runtime_error("KiCad stopped before the check was complete.");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        auto result = process.snapshot();
        require(result.status == GuiRunStatus::Finished && result.exit_code == 0,
                "KiCad DRC failed. Exit code " + std::to_string(result.exit_code) +
                (result.lines.empty() ? "." : ". " + result.lines.back()));
        return ZoneRefillOutput{read_copy(pcb), read_copy(report)};
    };
}

ZoneRefillStatus ZoneRefillResult::status() const {
    return token_.stop_requested() ? ZoneRefillStatus::Cancelled : status_;
}

ZoneRefillJob::ZoneRefillJob(ZoneRefillInput input, std::stop_token token)
    : input_(std::move(input)), token_(token) {}

ZoneRefillResult ZoneRefillJob::run(const ZoneRefillRunner& runner) const {
    ZoneRefillResult result(token_);
    try {
        if (token_.stop_requested()) return result;
        const auto saved = read_kicad_pcb(input_.board);
        describe(saved, result.saved_);
        auto check = runner(input_, ZoneCheck::Saved, token_);
        if (token_.stop_requested()) return result;
        require(check.board == input_.board, "The saved board changed during the check.");
        read_drc(check.drc_json, result.saved_);
        auto fresh = runner(input_, ZoneCheck::Refill, token_);
        if (token_.stop_requested()) return result;
        read_drc(fresh.drc_json, result.refilled_);
        auto candidate = std::make_shared<KiCadPcb>(copy_fills(saved, read_kicad_pcb(fresh.board)));
        describe(*candidate, result.refilled_);
        compare(result.saved_, result.refilled_, result.changed_, result.faults_);
        auto fills = check_zone_fills(*candidate);
        require(!fills.has_warnings(), fills.missing_fill_message());
        if (!fills.ok) result.faults_.push_back(fills.refusal_message());
        if (!result.faults_.empty()) {
            result.status_ = ZoneRefillStatus::Fault;
            result.reason_ = result.faults_.front();
            return result;
        }
        // Check the exact bytes that Apply will use, without a second refill.
        if (token_.stop_requested()) return result;
        auto final = runner({candidate->raw_text, input_.project, input_.rules}, ZoneCheck::Saved, token_);
        ZoneFillView verified;
        read_drc(final.drc_json, verified);
        require(final.board == candidate->raw_text && verified.opens == result.refilled_.opens &&
                    verified.violations == result.refilled_.violations,
                "The saved result does not match the refill check.");
        result.candidate_ = std::move(candidate);
        result.status_ = ZoneRefillStatus::Verified;
    } catch (const std::exception& error) {
        result.reason_ = error.what();
    }
    return result;
}

ZoneRefillPreview::ZoneRefillPreview(ZoneRefillInput input) {
    edit(std::move(input));
}

void ZoneRefillPreview::edit(ZoneRefillInput input) {
    auto next = std::make_shared<KiCadPcb>(read_kicad_pcb(input.board));
    std::vector<std::string> affected;
    // A change to a high priority zone can change each zone below it.
    for (const auto& zone : next->zones) {
        if (copper(zone)) {
            const auto label = zone.name.empty() ? "Zone " + std::to_string(zone.top_level_index) : zone.name;
            affected.push_back(zone.uuid.empty() ? label : zone.uuid);
        }
    }
    cancel();
    board_ = std::move(next);
    project_ = std::move(input.project);
    rules_ = std::move(input.rules);
    affected_ = std::move(affected);
    prior_.reset();
    stale_ = true;
}

ZoneRefillJob ZoneRefillPreview::begin() {
    cancel();
    active_ = std::stop_source{};
    return ZoneRefillJob({board_->raw_text, project_, rules_}, active_.get_token());
}

void ZoneRefillPreview::cancel() {
    active_.request_stop();
}

bool ZoneRefillPreview::apply(const ZoneRefillResult& result) {
    if (result.token_ != active_.get_token() || result.status() != ZoneRefillStatus::Verified ||
        !result.candidate_) return false;
    // Each token identifies one job on one revision. Consume it before the next edit.
    active_ = std::stop_source{std::nostopstate};
    prior_ = std::move(board_);
    prior_stale_ = stale_;
    prior_affected_ = std::move(affected_);
    affected_.clear();
    board_ = result.candidate_;
    stale_ = false;
    return true;
}

bool ZoneRefillPreview::undo() {
    if (!prior_) return false;
    cancel();
    board_ = std::move(prior_);
    stale_ = prior_stale_;
    affected_ = std::move(prior_affected_);
    return true;
}

}  // namespace kr
