// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

inline constexpr std::string_view materials_schema = "kr.materials.v1";

// Grid order is cure, temperature, then frequency (fastest).
// An empty axis is independent of that variable. A singleton applies only at
// that coordinate. If all axes are empty, the property is a scalar.
// log_log uses positive ordinates and absolute temperature (K) or frequency (Hz).
struct MaterialProperty {
    std::string unit;
    std::vector<double> temperature_k, frequency_hz, values;
    double plus_minus = 0;  // Absolute half width in the same units.
    bool log_log = false;
    std::vector<double> cure_fraction{}; // [0,1]. Always linear between cure states.
};

// Canonical property names: k, cp, E, CTE, Tg, Dk, Df, sigma, D_m, C_sat,
// beta_m. Store orthotropic stiffness as C11, C12, ... in Pa and Prony branches
// as paired Prony.g.N (fraction) and Prony.tau.N (s) properties. A CTE curve
// crossing scalar Tg must include a shared knot there for continuous segments.
struct MultiphysicsMaterial {
    std::string form;  // bulk, plated or cured
    std::string source, license;
    std::map<std::string, MaterialProperty, std::less<>> properties;
};

using MultiphysicsMaterials = std::map<std::string, MultiphysicsMaterial, std::less<>>;
MultiphysicsMaterials baseline_materials();
std::string materials_json(const MultiphysicsMaterials& library);
MultiphysicsMaterials read_materials_json(std::string_view json);

struct PropertyContext {
    std::optional<double> temperature_k, frequency_hz;
    std::string process_form;  // Empty accepts the selected record's form.
    bool allow_extrapolation = false;
    std::optional<double> cure_fraction{};
};

struct ResolvedProperty {
    std::optional<double> value;
    double plus_minus = 0;
    std::string unit, diagnostic, warning;
};

// Malformed records throw invalid_argument. Missing context/data returns no value.
ResolvedProperty resolve_property(const MultiphysicsMaterial& material,
                                  std::string_view property, const PropertyContext& context);

// Keep a copy so a solver can outlive the input library. Solver lookups are
// strict. Only direct queries can request extrapolation and receive a warning.
struct MaterialSelection {
    MultiphysicsMaterial material;
    PropertyContext context;
    double require(std::string_view property, std::string_view unit,
                   std::optional<double> temperature_k = {}, std::optional<double> frequency_hz = {}) const;
};
std::shared_ptr<const MaterialSelection> select_material(const MultiphysicsMaterial&, PropertyContext);

}  // namespace kr
