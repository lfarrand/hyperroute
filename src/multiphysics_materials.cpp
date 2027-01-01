// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiphysics_materials.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
using Axis = std::vector<double>;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool label(std::string_view s) {
    // The JSON reader passes literal bytes through. Reject malformed UTF-8
    // before it can enter a citation or the canonical JSON.
    if (s.find_first_not_of(' ') == s.npos) return false;
    while (!s.empty()) {
        const auto c = static_cast<unsigned char>(s.front());
        s.remove_prefix(1);
        if (c < 32) return false;
        if (c < 128) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        const unsigned n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (s.size() < n) return false;
        unsigned cp = c & (63u >> n);
        for (unsigned char part : s.substr(0, n)) {
            if ((part & 192) != 128) return false;
            cp = cp * 64 + (part & 63);
        }
        if ((n == 2 && cp < 2048) || (n == 3 && cp < 65536) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
        s.remove_prefix(n);
    }
    return true;
}

std::size_t extent(const Axis& a) { return std::max<std::size_t>(1, a.size()); }

bool physical(std::string_view name, double value) {
    if (name == "Dk") return value >= 1;
    if (name == "Df" || name == "sigma") return value >= 0;
    if (name == "nu") return value > -1 && value < 0.5;
    if (name.starts_with("Prony.g.")) return value > 0 && value < 1;
    if (name == "k" || name == "cp" || name == "E" || name == "D_m" || name == "C_sat" ||
        name.starts_with("Prony.tau.")) return value > 0;
    return true;
}

void validate(const MultiphysicsMaterial& m) {
    require(label(m.source) && label(m.license), "missing source or redistribution license");
    require(m.form == "bulk" || m.form == "plated" || m.form == "cured", "invalid process form");
    require(!m.properties.empty(), "empty material");
    const MaterialProperty* first_weight = nullptr;
    Axis weights;
    for (const auto& [name, p] : m.properties) {
        require(label(name) && label(p.unit), "missing property name or unit");
        for (const auto* axis : {&p.temperature_k, &p.frequency_hz}) {
            double last = 0;
            for (double x : *axis) {
                require(std::isfinite(x) && x > last, "axis must be positive and increasing");
                last = x;
            }
        }
        double previous = -1;
        for (double x : p.cure_fraction) {
            require(x >= 0 && x <= 1 && x > previous, "invalid cure fraction");
            previous = x;
        }
        const auto rows = p.values.size() / extent(p.frequency_hz);
        require(p.values.size() % extent(p.frequency_hz) == 0 &&
                rows % extent(p.temperature_k) == 0 &&
                rows / extent(p.temperature_k) == extent(p.cure_fraction), "invalid grid");
        require(std::isfinite(p.plus_minus) && p.plus_minus >= 0, "invalid uncertainty");
        for (double y : p.values) {
            require(std::isfinite(y) && (!p.log_log || y > 0), "invalid ordinate");
            require(physical(name, y), "invalid material property");
        }
    }
    for (const auto& [name, p] : m.properties) {
        if (!name.starts_with("Prony.")) continue;
        const bool weight = name.starts_with("Prony.g.");
        require(weight || name.starts_with("Prony.tau."), "invalid Prony term");
        const auto index = name.substr(weight ? 8 : 10);
        require(!index.empty() && index.find_first_not_of("0123456789") == index.npos &&
                m.properties.contains((weight ? "Prony.tau." : "Prony.g.") + index),
                "unpaired Prony term");
        require(p.unit == (weight ? "1" : "s"), "invalid Prony unit");
        if (weight) {
            if (!first_weight) {
                first_weight = &p;
                weights.resize(p.values.size());
            }
            require(first_weight->log_log == p.log_log &&
                    first_weight->temperature_k == p.temperature_k &&
                    first_weight->frequency_hz == p.frequency_hz &&
                    first_weight->cure_fraction == p.cure_fraction, "inconsistent Prony grids");
            for (std::size_t i = 0; i < weights.size(); ++i) {
                weights[i] += p.values[i];
                require(weights[i] < 1, "no equilibrium modulus");
            }
        }
    }
    if (m.properties.contains("Tg")) {
        const auto& tg = m.properties.at("Tg");
        require(tg.temperature_k.empty() && tg.frequency_hz.empty() && tg.cure_fraction.empty() &&
                tg.unit == "K" && tg.values.front() > 0, "Tg must be a scalar in K");
        if (m.properties.contains("CTE")) {
            const auto& t = m.properties.at("CTE").temperature_k;
            const double transition = tg.values.front();
            require(t.empty() || transition <= t.front() || transition >= t.back() ||
                    std::binary_search(t.begin(), t.end(), transition), "missing CTE knot at Tg");
        }
    }
}

const Json& field(const Json& object, const char* key, Kind kind) {
    const auto entry = object.obj_val.find(key);
    require(entry != object.obj_val.end() && entry->second.kind == kind, key);
    return entry->second;
}

Axis numbers(const Json& j, const char* key) {
    Axis a;
    for (const auto& n : field(j, key, Kind::Array).arr_val) {
        require(n.kind == Kind::Number, "expected number");
        a.push_back(n.num_val);
    }
    return a;
}

void array(std::ostream& out, const Axis& a) {
    out << '[';
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (i) out << ',';
        out << (a[i] == 0 ? 0 : a[i]);
    }
    out << ']';
}

struct Interval {
    std::size_t lo = 0, hi = 0;
    double fraction = 0;
};

Interval bracket(const Axis& axis, double x, bool log_log) {
    if (axis.size() < 2) return {};
    auto it = std::lower_bound(axis.begin(), axis.end(), x);
    const auto hi = std::clamp<std::size_t>(it - axis.begin(), 1, axis.size() - 1);
    const double a = axis[hi - 1], b = axis[hi];
    if (x == a || x == b) return {hi - 1, hi, x == a ? 0. : 1.};
    // Avoid an overflowing ratio for wide tables and cancellation for close knots.
    auto distance = [a](double value) {
        if (value >= a / 2 && value <= a * 2) return std::log1p((value - a) / a);
        return std::log(value) - std::log(a);
    };
    return {hi - 1, hi, log_log ? distance(x) / distance(b) : (x - a) / (b - a)};
}

}  // namespace

MultiphysicsMaterials read_materials_json(std::string_view text) {
    Json root;
    std::string reason;
    if (!detail::StrictJsonParser(text).parse(root, reason)) throw std::invalid_argument(reason);
    require(root.obj_val.size() == 2 && field(root, "schema", Kind::String).str_val == materials_schema,
            "invalid materials schema");
    MultiphysicsMaterials library;
    for (const auto& [id, row] : field(root, "materials", Kind::Object).obj_val) {
        require(label(id) && row.obj_val.size() == 4, "invalid record");
        auto& m = library[id];
        // Read the original v1 spelling as well. Never accept both.
        m.form = field(row, row.obj_val.contains("form") ? "form" : "process_form", Kind::String).str_val;
        m.source = field(row, "source", Kind::String).str_val;
        m.license = field(row, "license", Kind::String).str_val;
        for (const auto& [name, p] : field(row, "properties", Kind::Object).obj_val) {
            const bool cure = p.obj_val.contains("cure_fraction");
            require(p.obj_val.size() == (cure ? 7u : 6u), "invalid property");
            m.properties[name] = {field(p, "unit", Kind::String).str_val,
                                  numbers(p, "temperature_k"), numbers(p, "frequency_hz"),
                                  numbers(p, "values"), field(p, "plus_minus", Kind::Number).num_val,
                                  field(p, "log_log", Kind::Bool).bool_val,
                                  cure ? numbers(p, "cure_fraction") : Axis{}};
        }
        validate(m);
    }
    require(!library.empty(), "empty library");
    return library;
}

std::string materials_json(const MultiphysicsMaterials& library) {
    require(!library.empty(), "empty library");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << std::boolalpha
        << "{\"schema\":\"" << materials_schema << "\",\"materials\":{";
    for (const auto& [id, m] : library) {
        validate(m);
        require(label(id), "empty material id");
        if (id != library.begin()->first) out << ',';
        out << std::quoted(id) << ":{\"process_form\":" << std::quoted(m.form)
            << ",\"source\":" << std::quoted(m.source) << ",\"license\":" << std::quoted(m.license)
            << ",\"properties\":{";
        for (const auto& [name, p] : m.properties) {
            if (name != m.properties.begin()->first) out << ',';
            out << std::quoted(name) << ":{\"unit\":" << std::quoted(p.unit)
                << ",\"temperature_k\":";
            array(out, p.temperature_k);
            out << ",\"frequency_hz\":";
            array(out, p.frequency_hz);
            if (!p.cure_fraction.empty()) {
                out << R"(,"cure_fraction":)";
                array(out, p.cure_fraction);
            }
            out << ",\"values\":";
            array(out, p.values);
            out << ",\"plus_minus\":" << (p.plus_minus == 0 ? 0 : p.plus_minus) << ",\"log_log\":" << p.log_log << '}';
        }
        out << "}}";
    }
    return out.str() + "}}";
}

ResolvedProperty resolve_property(const MultiphysicsMaterial& m, std::string_view name,
                                  const PropertyContext& context) {
    validate(m);
    ResolvedProperty result;
    auto fail = [&](const char* reason) {
        result.diagnostic = reason;
        return result;
    };
    if (!context.process_form.empty() && context.process_form != m.form)
        return fail("process_form_mismatch");
    const auto it = m.properties.find(name);
    if (it == m.properties.end()) return fail("property_absent");
    const auto& p = it->second;
    if (!p.temperature_k.empty() && !context.temperature_k) return fail("missing_temperature");
    if (!p.frequency_hz.empty() && !context.frequency_hz) return fail("missing_frequency");
    if (!p.cure_fraction.empty() && !context.cure_fraction) return fail("missing_cure");
    const double cure = context.cure_fraction.value_or(0);
    if (!(cure >= 0 && cure <= 1)) return fail("out_of_measured_range");
    const double t = context.temperature_k.value_or(1), f = context.frequency_hz.value_or(1);
    if (!(std::isfinite(t) && t > 0 && std::isfinite(f) && f > 0))
        return fail("out_of_measured_range");
    auto outside = [](const Axis& axis, double x) {
        return !axis.empty() && (x < axis.front() || x > axis.back());
    };
    if (outside(p.temperature_k, t) || outside(p.frequency_hz, f) || outside(p.cure_fraction, cure)) {
        if (!context.allow_extrapolation) return fail("out_of_measured_range");
        result.warning = "extrapolated_outside_measured_range";
    }
    const auto planes = bracket(p.cure_fraction, cure, false);
    const auto rows = bracket(p.temperature_k, t, p.log_log);
    const auto cols = bracket(p.frequency_hz, f, p.log_log);
    auto mix = [&](double a, double b, double s) {
        if (s == 0 || a == b) return a;
        if (s == 1) return b;
        if (!p.log_log) return std::lerp(a, b, s);
        const double y = std::exp(std::lerp(std::log(a), std::log(b), s));
        // Roundoff in exp(log(y)) can move a sample past a nearby endpoint.
        return s > 0 && s < 1 ? std::clamp(y, std::min(a, b), std::max(a, b)) : y;
    };
    auto sample = [&](std::size_t row) {
        const auto offset = row * extent(p.frequency_hz);
        return mix(p.values[offset + cols.lo], p.values[offset + cols.hi], cols.fraction);
    };
    auto plane = [&](std::size_t i) {
        const auto offset = i * extent(p.temperature_k);
        return mix(sample(offset + rows.lo), sample(offset + rows.hi), rows.fraction);
    };
    const double value = std::lerp(plane(planes.lo), plane(planes.hi), planes.fraction);
    if (!std::isfinite(value) || (p.log_log && value <= 0) || !physical(name, value))
        return fail("out_of_measured_range");
    result.value = value;
    result.unit = p.unit;
    result.plus_minus = p.plus_minus;
    return result;
}

std::shared_ptr<const MaterialSelection> select_material(const MultiphysicsMaterial& m, PropertyContext context) {
    validate(m);
    if (!context.process_form.empty() && context.process_form != m.form)
        throw std::invalid_argument("process_form_mismatch");
    return std::make_shared<const MaterialSelection>(m, std::move(context));
}

double MaterialSelection::require(std::string_view name, std::string_view unit,
                                  std::optional<double> temperature, std::optional<double> frequency) const {
    auto query = context;
    if (temperature) query.temperature_k = temperature;
    if (frequency) query.frequency_hz = frequency;
    // These solvers have no common warning channel. Never discard a range warning.
    query.allow_extrapolation = false;
    const auto result = resolve_property(material, name, query);
    if (!result.value) throw std::invalid_argument(result.diagnostic);
    if (result.unit != unit) throw std::invalid_argument("unit_mismatch");
    return *result.value;
}

MultiphysicsMaterials baseline_materials() {
    // Selected facts only. The redistribution statement covers this original
    // compilation, never the cited sheets. Half widths are screening assumptions,
    // not manufacturer guarantees. Replace them with lot data for qualification.
    MultiphysicsMaterials db;
    auto record = [&](const char* id, const char* form, const char* source) -> auto& {
        auto& m = db[id];
        m.form = form;
        m.source = source;
        m.license = "AGPL-3.0-or-later compilation. Source documents excluded. Assumed +/- bounds.";
        return m.properties;
    };
    auto scalar = [](const char* unit, double value, double allowance) {
        return MaterialProperty{unit, {}, {}, {value}, allowance, false};
    };
    auto& cu = record("Cu", "bulk", "IEC 60028 annealed copper, IACS and alpha20. "
                      "k estimate from Wiedemann-Franz with L = 2.44e-8 W ohm/K^2. "
                      "cp from NIST SRD 69, Cu solid Shomate, Chase 1998");
    cu["sigma"] = {"S/m", {293.15, 313.15, 333.15, 353.15, 373.15}, {},
                   {58e6, 58e6 / 1.0786, 58e6 / 1.1572, 58e6 / 1.2358, 58e6 / 1.3144}, 1e6};
    auto heat_conduction = [](const MaterialProperty& sigma) {
        auto k = sigma;
        k.unit = "W/(m K)";
        k.plus_minus = 30;
        for (std::size_t i = 0; i < k.values.size(); ++i)
            k.values[i] *= 2.44e-8 * k.temperature_k[i];
        return k;
    };
    cu["k"] = heat_conduction(cu.at("sigma"));
    cu["cp"] = {"J/(kg K)", {300, 350, 400, 450, 500}, {}, {385, 392, 398, 404, 409}, 5};
    auto& plated = record("Cu-plated", "plated", "Properties of Copper Layers Deposited by Electroplating "
           "on an Agglomerated Copper Seed Layer, 600 nm conventional deposit, 2.6 uohm cm. "
           "Model assumes 20 C, IEC 60028 alpha20 and Wiedemann-Franz L = 2.44e-8 W ohm/K^2");
    plated["sigma"] = cu.at("sigma");
    for (auto& value : plated["sigma"].values) value /= 58e6 * 2.6e-8;
    plated["sigma"].plus_minus = 5e6;
    plated["k"] = heat_conduction(plated.at("sigma"));
    record("Al-6061", "bulk", "Alcoa Alloy 6061 sheet and plate, T6 typical")
        ["k"] = scalar("W/(m K)", 167, 10);
    record("AlN", "bulk", "CeramTec Alunit AlN HP, typical")
        ["k"] = scalar("W/(m K)", 170, 15);
    auto& fr = record("FR-4", "cured", "Isola 370HR laminate data sheet, DSC and 1-10 GHz");
    fr["Dk"] = {"1", {}, {1e9, 2e9, 5e9, 1e10}, {4.17, 4.04, 3.92, 3.92}, 0.2};
    fr["Df"] = {"1", {}, {1e9, 2e9, 5e9, 1e10}, {0.0161, 0.021, 0.025, 0.025}, 0.003};
    fr["k"] = scalar("W/(m K)", 0.4, 0.1);
    fr["Tg"] = scalar("K", 453.15, 5);
    auto& bt = record("BT", "cured", "Mitsubishi Gas Chemical CCL-HL820WDI, Chip-LED BT, TMA and 1 GHz");
    bt["Dk"] = {"1", {}, {1e9}, {5.7}, 0.3};
    bt["Df"] = {"1", {}, {1e9}, {0.020}, 0.003};
    bt["Tg"] = scalar("K", 453.15, 5);
    // Retain separate measured slopes: the sheet does not bound a transition curve.
    bt["CTE_z_below_Tg"] = scalar("1/K", 45e-6, 5e-6);
    bt["CTE_z_above_Tg"] = scalar("1/K", 180e-6, 20e-6);
    bt["CTE_xy"] = scalar("1/K", 15e-6, 2e-6);
    bt["E"] = scalar("Pa", 25e9, 2e9);
    auto& abf = record("ABF", "cured", "Ajinomoto Fine-Techno GX-T31 film data, tabulated in PMC10575375");
    abf["E"] = scalar("Pa", 7.5e9, 1e9);
    abf["Tg"] = scalar("K", 445.15, 5);
    record("PTFE", "bulk", "Chemours Teflon PTFE fluoropolymer resin properties handbook")
        ["k"] = scalar("W/(m K)", 0.25, 0.03);
    auto& pi = record("polyimide", "cured", "DuPont Kapton HN film, summary of properties");
    pi["cp"] = scalar("J/(kg K)", 1090, 100);
    pi["E"] = {"Pa", {296.15, 473.15}, {}, {2.5e9, 2e9}, 0.3e9};
    pi["nu"] = scalar("1", 0.34, 0.04);
    pi["CTE"] = scalar("1/K", 20e-6, 5e-6);
    record("SAC305", "bulk", "Indium Corporation solder alloy directory, Sn96.5Ag3Cu0.5")
        ["solidus"] = scalar("K", 490.15, 1);
    record("SnPb", "bulk", "Indium Corporation solder alloy directory, eutectic Sn63Pb37")
        ["solidus"] = scalar("K", 456.15, 1);
    record("capillary-underfill", "cured", "Henkel LOCTITE 3563 TDS, ASTM F433")
        ["k"] = scalar("W/(m K)", 0.38, 0.05);
    record("EMC", "cured", "Sumitomo Bakelite SUMIKON EME-G770H Type D, SB-U-02-004")
        ["k"] = scalar("W/(m K)", 1, 0.1);
    auto& si = record("Si", "bulk", "McSkimin and Andreatch, J Appl Phys 35, 2161, cubic Si");
    si["C11"] = scalar("Pa", 165.7e9, 1e9);
    si["C12"] = scalar("Pa", 63.9e9, 1e9);
    si["C44"] = scalar("Pa", 79.6e9, 1e9);
    // Cubic symmetry in the crystal axes.
    si["C22"] = si["C33"] = si.at("C11");
    si["C13"] = si["C23"] = si.at("C12");
    si["C55"] = si["C66"] = si.at("C44");
    record("SiC", "bulk", "Cree 4H-SiC substrate physical properties")
        ["density"] = scalar("kg/m3", 3210, 20);
    record("GaN", "bulk", "Slack et al., J Crystal Growth 246, 287, bulk GaN near room temperature")
        ["k"] = scalar("W/(m K)", 230, 30);
    record("air", "bulk", "Lemmon and Jacobsen, Int J Thermophys 25, 21, dry air at 1 atm")
        ["k"] = {"W/(m K)", {300, 400, 500}, {}, {0.0264, 0.0335, 0.0399}, 0.001};
    record("NiZn", "bulk", "Fair-Rite 43 material data sheet, initial permeability")
        ["mu_i"] = scalar("1", 800, 200);
    record("MnZn", "bulk", "TDK SIFERRIT N87 material sheet, initial permeability")
        ["mu_i"] = scalar("1", 2200, 550);
    return db;
}

}  // namespace kr
