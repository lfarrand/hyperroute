// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/part_heights.hpp"

#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "height_plan.hpp"

namespace kr {

#ifdef KR_STEP_HEIGHTS
std::optional<double> step_top_mm(const std::filesystem::path& file);
#endif

namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;

double number(const Json& v, bool coordinate = false) {
    if (v.kind != Kind::Number || !std::isfinite(v.num_val * 1000) || (!coordinate && v.num_val < 0))
        throw std::invalid_argument("Check the height or the coordinate in mm.");
    return v.num_val;
}

HeightArea read_area(const Json& v) {
    const auto& obj = v.obj_val;
    if (obj.size() != 3 || !obj.contains("side") || !obj.contains("box_mm") || !obj.contains("max_mm"))
        throw std::invalid_argument("Give each area a side, box_mm and max_mm.");
    const auto& side = obj.at("side").str_val;
    const auto& b = obj.at("box_mm").arr_val;
    if ((side != "Front" && side != "Back") || b.size() != 4)
        throw std::invalid_argument("Use Front or Back and four coordinates.");
    Box box{number(b[0], true) * 1000, -number(b[3], true) * 1000,
            number(b[2], true) * 1000, -number(b[1], true) * 1000};
    if (box.x0 >= box.x1 || box.y0 >= box.y1)
        throw std::invalid_argument("Put the minimum coordinates first.");
    return {box, side == "Front" ? PlacerSide::Front : PlacerSide::Back, number(obj.at("max_mm"))};
}

std::optional<double> field_mm(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    double mm = 0;
    const auto end = text.data() + text.size();
    const auto result = kr::from_chars_double(text.data(), end, mm);
    if (result.ec != std::errc{} || !std::isfinite(mm) || mm <= 0) return {};
    std::string_view unit(result.ptr, static_cast<std::size_t>(end - result.ptr));
    while (!unit.empty() && unit.front() == ' ') unit.remove_prefix(1);
    while (!unit.empty() && unit.back() == ' ') unit.remove_suffix(1);
    if (!unit.empty() && unit != "mm") return {};
    return mm;
}

using ModelCache = std::map<std::string, PartHeight>;

PartHeight model_box(const std::string& name, const HeightPlan& plan) {
    if (auto it = plan.model_top_mm.find(name); it != plan.model_top_mm.end())
        return {it->second, "model_top_mm:" + name};
#ifdef KR_STEP_HEIGHTS
    // Read only files in the library that the user selected.
    namespace fs = std::filesystem;
    const char* dir = std::getenv("KICAD10_3DMODEL_DIR");
    const auto slash = name.find('/');
    const auto prefix = name.substr(0, slash);
    if (!dir || !*dir || slash == std::string::npos ||
        (prefix != "${KISYS3DMOD}" && !(prefix.starts_with("${KICAD") && prefix.ends_with("_3DMODEL_DIR}"))))
        return {};
    const auto tail = name.substr(slash + 1);
    if (tail.empty() || tail.front() == '/' || tail.find_first_of(":\\") != std::string::npos ||
        tail.find('\0') != std::string::npos) return {};
    fs::path relative(tail);
    if (relative.extension() == ".wrl") relative.replace_extension(".step");
    if (relative.extension() != ".step" && relative.extension() != ".stp") return {};
    std::error_code ec;
    const auto root = fs::canonical(dir, ec);
    if (ec) return {};
    const auto file = fs::canonical(root / relative, ec);
    if (ec || !fs::is_regular_file(file, ec)) return {};
    const auto key = file.lexically_relative(root);
    if (key.empty() || *key.begin() == "..") return {};
    if (auto top = step_top_mm(file)) return {top, "STEP:" + key.generic_string()};
#endif
    return {};
}

double axis(const KiCadSExpr& model, const char* key, std::size_t index, double fallback) {
    const auto* group = model.find(key);
    if (!group) return fallback;
    const auto* xyz = group->find("xyz");
    if (!xyz || xyz->size() != 4) throw std::invalid_argument("Check the model transform.");
    return xyz->number_at(index);
}

PartHeight resolve(const PlacementPart& part, const KiCadSExpr& fp, const HeightPlan& plan, ModelCache& cache) {
    for (const auto* key : {"Height", "Height_mm"}) {
        const auto field = part.fields.find(key);
        if (field != part.fields.end()) {
            if (auto mm = field_mm(field->second)) return {mm, std::string("field:") + key};
        }
    }
    if (auto it = plan.parts_mm.find(part.mpn); it != plan.parts_mm.end())
        return {it->second, "parts_mm:" + part.mpn};

    PartHeight highest;
    for (const auto* model : fp.find_all("model")) {
        if (const auto* hide = model->find("hide"); hide && hide->atom_at(1) == "yes") continue;
        const auto& name = model->atom_at(1);
        const double scale = axis(*model, "scale", 3, 1);
        // A tilt changes the axis of the box. Do not use the local Z value in this case.
        if (scale <= 0 || axis(*model, "rotate", 1, 0) != 0 || axis(*model, "rotate", 2, 0) != 0 ||
            model->find("at")) return {};
        auto [entry, first] = cache.try_emplace(name);
        if (first) entry->second = model_box(name, plan);
        const auto& box = entry->second;
        if (!box.mm) return {};
        const double z = *box.mm * scale + axis(*model, "offset", 3, 0);
        if (!std::isfinite(z)) return {};
        if (z > highest.mm.value_or(0)) highest = {z, box.source};
    }
    return highest;
}

}  // namespace

HeightPlan parse_height_plan(std::string_view text) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    return detail::read_height_plan(root);
}

HeightPlan detail::read_height_plan(const JsonValue& root) {
    if (root.kind != Kind::Object) throw std::invalid_argument("Use a JSON object for the height plan.");
    HeightPlan plan;
    for (const auto& [name, value] : root.obj_val) {
        if (name == "areas" && value.kind == Kind::Array) {
            for (const auto& area : value.arr_val) plan.areas.push_back(read_area(area));
        } else if ((name == "parts_mm" || name == "model_top_mm") && value.kind == Kind::Object) {
            auto& data = name == "parts_mm" ? plan.parts_mm : plan.model_top_mm;
            for (const auto& [key, item] : value.obj_val) {
                if (key.empty() || number(item) <= 0)
                    throw std::invalid_argument("Give a name and a positive height.");
                data.emplace(key, item.num_val);
            }
        } else {
            throw std::invalid_argument("Check the height plan key and type: " + name);
        }
    }
    return plan;
}

PartHeights resolve_part_heights(const KiCadPcb& pcb, const PlacementBoard& board, const HeightPlan& plan) {
    PartHeights heights;
    heights.areas = plan.areas;
    ModelCache cache;
    for (const auto& part : board.parts)
        heights.parts.push_back(resolve(part, pcb.root.items.at(part.top_level_index), plan, cache));
    return heights;
}

const PartHeight& PartHeights::at(const PlacerPart& part) const {
    static const PartHeight unknown;
    if (!part.source_order || *part.source_order >= parts.size()) return unknown;
    return parts[*part.source_order];
}

}  // namespace kr
