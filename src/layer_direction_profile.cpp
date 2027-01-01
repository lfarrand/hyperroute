// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layer_direction_profile.hpp"

#include "kr/board.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>

namespace kr {
namespace {

using Json = detail::JsonValue;
constexpr std::array<std::string_view, 5> labels{"H", "45", "V", "135", "ANY"};

LayerAxis axis_of(std::string_view token) {
    const auto it = std::find(labels.begin(), labels.end(), token);
    if (it == labels.end()) throw std::invalid_argument("invalid layer direction");
    return static_cast<LayerAxis>(it - labels.begin());
}

bool copper_name(std::string_view s) {
    if (s == "F.Cu" || s == "B.Cu") return true;
    if (!s.starts_with("In") || !s.ends_with(".Cu") || s.size() < 6 || s[2] == '0') return false;
    int n = 0;
    const auto end = s.data() + s.size() - 3;
    const auto r = std::from_chars(s.data() + 2, end, n);
    return r.ec == std::errc{} && r.ptr == end && n >= 1 && n <= 30;
}

double weight(const Json& v, double minimum, const std::string& field) {
    if (v.kind != Json::Kind::Number || !std::isfinite(v.num_val) || v.num_val < minimum || v.num_val > 100)
        throw std::invalid_argument(field + " must be a number from " + std::to_string(minimum) + " to 100");
    return v.num_val;
}

std::string decimal(double value) {
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general);
    return {buf, r.ptr};
}

}  // namespace

void LayerDirectionProfile::check_layer(const std::string& name) const {
    if (!copper_name(name) || (!layers_.empty() && std::count(layers_.begin(), layers_.end(), name) != 1))
        throw std::invalid_argument("unknown copper layer: " + name);
}

LayerDirectionProfile::LayerDirectionProfile(std::vector<std::string> copper, std::string_view json)
    : layers_(std::move(copper)) {
    std::set<std::string> seen;
    if (layers_.empty()) throw std::invalid_argument("empty stack");
    for (const auto& layer : layers_)
        if (!copper_name(layer) || !seen.insert(layer).second) throw std::invalid_argument("invalid copper stack");
    read_json(json);
}

LayerDirectionProfile LayerDirectionProfile::project(std::string_view json) {
    LayerDirectionProfile profile;
    profile.read_json(json);
    return profile;
}

void LayerDirectionProfile::bind(const Board& board) {
    std::vector<std::string> names;
    for (const auto& layer : board.layers) names.push_back(layer.name);
    bind(names);
}

void LayerDirectionProfile::bind(const std::vector<std::string>& copper) {
    if (copper.empty()) throw std::invalid_argument("empty copper stack");
    auto require_layer = [&](const std::string& name) {
        if (std::count(copper.begin(), copper.end(), name) != 1)
            throw std::invalid_argument("unknown or ambiguous copper layer: " + name);
    };
    for (const auto& entry : directions_) require_layer(entry.first);
    for (const auto& entry : avoidance_) require_layer(entry.first);
    layers_ = copper;
}

void LayerDirectionProfile::read_json(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    if (root.kind != Json::Kind::Object) throw std::invalid_argument("expected routing profile object");
    for (const auto& [key, value] : root.obj_val) {
        if (key == "via_weight") via_weight_ = weight(value, 0.01, key);
        else if (key == "off_axis_penalty") penalty_ = weight(value, 0, key);
        else if ((key == "directions" || key == "avoidance") && value.kind == Json::Kind::Object) {
            for (const auto& [name, v] : value.obj_val) {
                check_layer(name);
                if (key == "directions") directions_[name] = axis_of(v.str_val);
                else avoidance_[name] = weight(v, 1, "avoidance." + name);
            }
        } else throw std::invalid_argument("invalid routing profile field: " + key);
    }
}

void LayerDirectionProfile::set_direction(std::string_view specification) {
    const auto eq = specification.find('=');
    if (eq == specification.npos) throw std::invalid_argument("expected LAYER=DIRECTION");
    const std::string layer(specification.substr(0, eq));
    check_layer(layer);
    directions_[layer] = axis_of(specification.substr(eq + 1));
}

std::string LayerDirectionProfile::json() const {
    std::string out = "{\"via_weight\":" + decimal(via_weight_);
    if (penalty_) out += ",\"off_axis_penalty\":" + decimal(*penalty_);
    out += ",\"avoidance\":{";
    for (const auto& [name, value] : avoidance_) {
        if (out.back() != '{') out += ',';
        out += "\"" + name + "\":" + decimal(value);
    }
    out += "},\"directions\":{";
    for (const auto& [name, axis] : directions_) {
        if (out.back() != '{') out += ',';
        out += "\"" + name + "\":\"" + std::string(labels[static_cast<std::size_t>(axis)]) + "\"";
    }
    return out + "}}";
}

double LayerDirectionProfile::via_cost(double resolved_legacy_cost) const {
    const double cost = via_weight_ * resolved_legacy_cost;
    if (!std::isfinite(cost) || cost > std::numeric_limits<int>::max() / 8 || resolved_legacy_cost < 0) throw std::invalid_argument("invalid via cost");
    return cost;
}

LayerSteps LayerDirectionProfile::steps(std::size_t layer, double legacy_penalty, float split_penalty,
                                        float layer_scale, bool coarse) const {
    const auto& name = layers_.at(layer);
    const auto selected = directions_.find(name);
    const auto avoid = avoidance_.find(name);
    const bool custom = selected != directions_.end();
    const auto axis = custom ? selected->second : (layer % 2 ? LayerAxis::vertical : LayerAxis::horizontal);
    // An explicit direction must work even with the router's zero default.
    const double fallback = custom && legacy_penalty == 0 ? 1.0 : (layers_.size() > 1 || custom ? legacy_penalty : 0);
    const double base = coarse && !custom && !legacy_penalty ? 0.05 : fallback;
    const float k = static_cast<float>(penalty_.value_or(base));
    if (!std::isfinite(k) || k < 0 || split_penalty < 0 || layer_scale < 0)
        throw std::invalid_argument("invalid grid weights");
    LayerSteps result{axis, {}};
    for (std::size_t d = 0; d < 8; ++d) {
        const float length = d % 2 ? std::numbers::sqrt2_v<float> : 1.0f;
        const auto delta = (d + 4 - static_cast<std::size_t>(axis)) % 4;
        const float pen = axis == LayerAxis::any || delta == 0 ? 0 : (delta == 2 ? k : k / 2);
        float cost = length * (1.0f + pen + split_penalty) * layer_scale;
        if (avoid != avoidance_.end()) cost *= static_cast<float>(avoid->second);
        if (!std::isfinite(cost)) throw std::invalid_argument("grid cost overflow");
        result.cost[d] = cost;
    }
    return result;
}

}  // namespace kr
