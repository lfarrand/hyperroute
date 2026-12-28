// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "dc_cases.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "boot_strap.hpp"
#include "kr/assembly_variant.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/part_data.hpp"
#include "kr/protection_audit.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/via_current.hpp"
#include "kr/vmin_signoff.hpp"
#include "kr/zone_fill_check.hpp"
#include "name_hint.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {
using Value = detail::JsonValue;
using Kind = Value::Kind;
using Limits = std::array<double, 2>;
constexpr auto label = kThermalDcDisclaimer;

void fields(const Value& v, std::initializer_list<std::string_view> allowed) {
    if (v.kind != Kind::Object) throw std::invalid_argument("expected an object");
    for (const auto& [key, value] : v.obj_val) {
        (void)value;
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
            throw UnknownDcField("unknown field " + detail::single_line(key) + detail::key_hint(key, allowed));
    }
}

const Value& get(const Value& v, const char* key, Kind type) {
    const auto it = v.obj_val.find(key);
    if (it == v.obj_val.end() || it->second.kind != type)
        throw std::invalid_argument(std::string("missing or invalid ") + key);
    return it->second;
}

const std::string& identifier(const std::string& s) {
    if (s.find_first_not_of(' ') == std::string::npos ||
        std::any_of(s.begin(), s.end(), [](unsigned char ch) { return ch < 32; }))
        throw std::invalid_argument("empty identifier or control character");
    return s;
}

const std::string& name_of(const Value& v, const char* key) {
    return identifier(get(v, key, Kind::String).str_val);
}

PadRef parse_pad_ref(const Value& obj) {
    fields(obj, {"ref", "pin"});
    return {name_of(obj, "ref"), name_of(obj, "pin")};
}

double finite_pos_number(const Value& v, const char* key) {
    const double x = get(v, key, Kind::Number).num_val;
    if (!std::isfinite(x) || !(x > 0.0))
        throw std::invalid_argument(std::string("invalid positive ") + key);
    return x;
}

double finite_nonneg_number(const Value& v, const char* key) {
    const double x = get(v, key, Kind::Number).num_val;
    if (!std::isfinite(x) || x < 0.0)
        throw std::invalid_argument(std::string("invalid non-negative ") + key);
    return x;
}

std::optional<std::int64_t> microvolts(const Value& v, const char* key) {
    if (!v.obj_val.contains(key)) return std::nullopt;
    const double x = get(v, key, Kind::Number).num_val;
    if (x != std::trunc(x) || std::abs(x) > static_cast<double>(kMaxPinMicrovolts))
        throw std::invalid_argument(std::string(key) + " must be a whole number of microvolts in range");
    return static_cast<std::int64_t>(x);
}

template <class E>
E choice(const Value& v, const char* key, std::initializer_list<E> values, const char* (*text)(E)) {
    const auto& name = name_of(v, key);
    for (const E value : values)
        if (name == text(value)) return value;
    throw std::invalid_argument(std::string("invalid ") + key + " " + name);
}

// Use the protection check selector (REF.PIN) or the original version 1 object.
// A string carries no bounds. Its min/max fields use the names in the report.
PadRef voltage_selector(const Value& v) {
    if (v.kind != Kind::String) return parse_pad_ref(v);
    PadRef pad;
    if (!split_protection_pin(identifier(v.str_val), pad.ref, pad.pin))
        throw std::invalid_argument("expected REF.PIN");
    return pad;
}

PadRef parse_voltage_pin(const Value& check, const char* key, MicrovoltBounds& bounds) {
    const auto low = std::string(key) + "_min_uv";
    const auto high = std::string(key) + "_max_uv";
    const auto it = check.obj_val.find(key);
    if (it != check.obj_val.end() && it->second.kind == Kind::String) {
        bounds = {microvolts(check, low.c_str()), microvolts(check, high.c_str())};
        return voltage_selector(it->second);
    }
    if (check.obj_val.contains(low) || check.obj_val.contains(high))
        throw std::invalid_argument("use REF.PIN with " + low + " or " + high);
    const auto& v = get(check, key, Kind::Object);
    fields(v, {"ref", "pin", "min_uv", "max_uv"});
    bounds = {microvolts(v, "min_uv"), microvolts(v, "max_uv")};
    return {name_of(v, "ref"), name_of(v, "pin")};
}

PinVoltageLimit parse_voltage_limit(const Value& check, const char* key) {
    PinVoltageLimit limit;
    if (!check.obj_val.contains(key)) return limit;
    const auto& v = get(check, key, Kind::Object);
    fields(v, {"uv", "source", "not_applicable"});
    if (v.obj_val.contains("not_applicable"))
        limit.not_applicable = get(v, "not_applicable", Kind::Bool).bool_val;
    limit.uv = microvolts(v, "uv");
    if (v.obj_val.contains("source")) limit.source = name_of(v, "source");
    return limit;
}

PinDriveSpec parse_drive(const Value& v) {
    fields(v, {"path", "source", "resistor", "state", "load"});
    PinDriveSpec drive;
    if (v.obj_val.contains("path"))
        drive.path = choice(v, "path", {DrivePath::DirectStrap, DrivePath::PullUp}, drive_path_name);
    if (v.obj_val.contains("source"))
        drive.source = voltage_selector(v.obj_val.at("source"));
    if (v.obj_val.contains("resistor")) drive.resistor = name_of(v, "resistor");
    if (v.obj_val.contains("state"))
        drive.state = choice(v, "state", {DriveState::Unknown, DriveState::Active, DriveState::Inactive},
                             drive_state_name);
    if (v.obj_val.contains("load")) {
        const auto& load = name_of(v, "load");
        if (load != "included" && load != "unknown")
            throw std::invalid_argument("invalid load " + load);
        drive.load_included = load == "included";
    }
    return drive;
}

// Omitted data stays empty. The check then reports `unassessed` with the reason.
std::vector<PinVoltageCheckSpec> parse_pin_voltage_states(const Value& states) {
    fields(states, {"startup", "normal", "shutdown"});
    std::vector<PinVoltageCheckSpec> specs;
    for (const auto state : {PowerState::Startup, PowerState::Normal, PowerState::Shutdown}) {
        const char* name = power_state_name(state);
        if (!states.obj_val.contains(name)) continue;
        const auto& checks = get(states, name, Kind::Array).arr_val;
        if (checks.empty()) throw std::invalid_argument(std::string("no pin voltage checks in ") + name);
        for (const auto& check : checks) {
            fields(check, {"input", "input_min_uv", "input_max_uv", "supply", "supply_min_uv",
                           "supply_max_uv", "reference", "drive", "maximum", "above_supply"});
            PinVoltageCheckSpec spec;
            spec.state = state;
            spec.input = parse_voltage_pin(check, "input", spec.input_bounds);
            if (check.obj_val.contains("supply") || check.obj_val.contains("supply_min_uv") ||
                check.obj_val.contains("supply_max_uv"))
                spec.supply = parse_voltage_pin(check, "supply", spec.supply_bounds);
            if (check.obj_val.contains("reference"))
                spec.reference = voltage_selector(check.obj_val.at("reference"));
            if (check.obj_val.contains("drive"))
                spec.drive = parse_drive(get(check, "drive", Kind::Object));
            spec.maximum = parse_voltage_limit(check, "maximum");
            spec.above_supply = parse_voltage_limit(check, "above_supply");
            specs.push_back(std::move(spec));
        }
    }
    if (specs.empty()) throw std::invalid_argument("no states in pin_voltage_states");
    return specs;
}

struct ParsedCaseInputs {
    VminCaseSpec vmin_spec;
    bool run_vmin_signoff = false;
};

// Use the same active loads for the solver and the limit check. The first load wins a tie.
std::map<std::string, const Value*> active_loads(const std::vector<Value>& terminals, bool check_limits) {
    std::map<std::string, const Value*> active;
    for (const auto& t : terminals) {
        if (!t.obj_val.contains("exclusive_group")) continue;
        if (!check_limits) throw std::invalid_argument("exclusive_group requires current_limits");
        const auto amps = get(t, "current_a", Kind::Number).num_val;
        if (amps > 0) throw std::invalid_argument("a source cannot be an exclusive load");
        auto& selected = active[name_of(t, "exclusive_group")];
        if (!selected || amps < get(*selected, "current_a", Kind::Number).num_val) selected = &t;
    }
    return active;
}

ParsedCaseInputs set_terminals(ThermalDcBoard& board,
                               const Value& c,
                               const std::string& case_name,
                               double grid_pitch_um,
                               std::optional<double> root_via_wall_um,
                               std::optional<double> root_ambient_c,
                               bool has_part_vmin_cache) {
    ParsedCaseInputs parsed;
    auto& vs = parsed.vmin_spec;
    vs.name = case_name;
    vs.net = name_of(c, "net");
    vs.grid_pitch_um = grid_pitch_um;
    vs.via_wall_um = root_via_wall_um;
    vs.ambient_c = root_ambient_c;

    const auto& ref = get(c, "reference", Kind::Object);
    vs.reference = parse_pad_ref(ref);

    if (c.obj_val.contains("via_wall_um")) {
        vs.via_wall_um = finite_pos_number(c, "via_wall_um");
        parsed.run_vmin_signoff = true;
    }
    if (root_via_wall_um) parsed.run_vmin_signoff = true;
    if (vs.via_wall_um) board.materials.via_plating_um = *vs.via_wall_um;

    if (c.obj_val.contains("ambient_c")) {
        const double tc = get(c, "ambient_c", Kind::Number).num_val;
        if (!std::isfinite(tc) || tc < -55.0 || tc > 200.0)
            throw std::invalid_argument("invalid ambient_c");
        vs.ambient_c = tc;
        parsed.run_vmin_signoff = true;
    }
    if (root_ambient_c) parsed.run_vmin_signoff = true;
    if (vs.ambient_c) board.materials.ambient_c = *vs.ambient_c;

    if (c.obj_val.contains("v_source_nom")) {
        vs.v_source_nom_v = finite_pos_number(c, "v_source_nom");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("v_source_min")) {
        vs.v_source_min_v = finite_pos_number(c, "v_source_min");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("v_min")) {
        const auto& vm = c.obj_val.at("v_min");
        if (vm.kind == Kind::Number) {
            if (!std::isfinite(vm.num_val) || !(vm.num_val > 0.0))
                throw std::invalid_argument("invalid positive v_min");
            vs.case_v_min_v = vm.num_val;
        } else if (vm.kind == Kind::Object) {
            for (const auto& [k, val] : vm.obj_val) {
                identifier(k);
                if (val.kind != Kind::Number || !std::isfinite(val.num_val) || !(val.num_val > 0.0))
                    throw std::invalid_argument("invalid v_min for " + k);
                vs.device_v_min_v.emplace(k, val.num_val);
            }
        } else {
            throw std::invalid_argument("v_min must be a number or object");
        }
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("device_v_min")) {
        for (const auto& [k, val] : get(c, "device_v_min", Kind::Object).obj_val) {
            identifier(k);
            if (val.kind != Kind::Number || !std::isfinite(val.num_val) || !(val.num_val > 0.0))
                throw std::invalid_argument("invalid device_v_min for " + k);
            vs.device_v_min_v[k] = val.num_val;
        }
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("max_sense_mohm")) {
        vs.default_max_sense_mohm = finite_nonneg_number(c, "max_sense_mohm");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("sense_current_threshold_a")) {
        vs.sense_current_threshold_a = finite_nonneg_number(c, "sense_current_threshold_a");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("via_cluster_pitch_um")) {
        vs.via_cluster_pitch_um = finite_pos_number(c, "via_cluster_pitch_um");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("delta_t_c")) {
        vs.delta_t_c = finite_pos_number(c, "delta_t_c");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("parallel_via_sharing_factor")) {
        const double sf = finite_pos_number(c, "parallel_via_sharing_factor");
        if (sf > 1.0) throw std::invalid_argument("parallel_via_sharing_factor must be <= 1.0");
        vs.parallel_via_sharing_factor = sf;
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("return_net")) {
        vs.return_net = name_of(c, "return_net");
        vs.include_return_drop = true;
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("include_return_drop")) {
        vs.include_return_drop = get(c, "include_return_drop", Kind::Bool).bool_val;
        if (vs.include_return_drop && vs.return_net.empty())
            throw std::invalid_argument("include_return_drop requires return_net");
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("return_reference")) {
        vs.return_reference = parse_pad_ref(get(c, "return_reference", Kind::Object));
        parsed.run_vmin_signoff = true;
    }
    if (c.obj_val.contains("return_terminals")) {
        for (const auto& rt : get(c, "return_terminals", Kind::Array).arr_val) {
            fields(rt, {"ref", "pin", "current_a"});
            vs.return_terminals.push_back(
                {name_of(rt, "ref"), name_of(rt, "pin"), get(rt, "current_a", Kind::Number).num_val});
        }
        parsed.run_vmin_signoff = true;
    }

    if (c.obj_val.contains("pin_voltage_states")) {
        vs.pin_voltage_checks = parse_pin_voltage_states(get(c, "pin_voltage_states", Kind::Object));
        parsed.run_vmin_signoff = true;
    }

    const auto& terminals = get(c, "terminals", Kind::Array).arr_val;
    if (terminals.empty()) throw std::invalid_argument("no terminals");
    const auto active = active_loads(terminals, c.obj_val.contains("current_limits"));
    std::set<std::pair<std::string, std::string>> seen;
    board.pad_currents.clear();
    auto add = [&](const std::string& part, const std::string& pin, double amps,
                   std::optional<double> voltage) {
        if (!seen.emplace(part, pin).second)
            throw std::invalid_argument("duplicate pad " + part + "-" + pin);
        const auto resolved = resolve_dc_terminal_pads(board, vs.net, part, pin);
        if (!resolved.ok)
            throw std::invalid_argument(resolved.error);
        board.pad_currents.push_back({vs.net, part, pin, amps, voltage});
    };
    double balance = 0.0;
    for (const auto& t : terminals) {
        fields(t, {"ref", "pin", "current_a", "v_min", "sense", "max_sense_mohm",
                   "kelvin_reference", "return_pin", "exclusive_group"});
        VminPinSpec ps;
        ps.ref = name_of(t, "ref");
        ps.pin = name_of(t, "pin");
        ps.current_a = get(t, "current_a", Kind::Number).num_val;
        if (t.obj_val.contains("exclusive_group") && active.at(name_of(t, "exclusive_group")) != &t)
            ps.current_a = 0.0;
        if (t.obj_val.contains("v_min")) {
            ps.v_min_v = finite_pos_number(t, "v_min");
            parsed.run_vmin_signoff = true;
        }
        if (t.obj_val.contains("sense")) {
            ps.is_sense = get(t, "sense", Kind::Bool).bool_val;
            parsed.run_vmin_signoff = true;
        }
        if (t.obj_val.contains("max_sense_mohm")) {
            ps.max_sense_mohm = finite_nonneg_number(t, "max_sense_mohm");
            parsed.run_vmin_signoff = true;
        }
        if (t.obj_val.contains("kelvin_reference")) {
            ps.kelvin_reference = parse_pad_ref(get(t, "kelvin_reference", Kind::Object));
            parsed.run_vmin_signoff = true;
        }
        if (t.obj_val.contains("return_pin")) {
            ps.return_pin = name_of(t, "return_pin");
            parsed.run_vmin_signoff = true;
        }
        balance -= ps.current_a;
        add(ps.ref, ps.pin, ps.current_a, std::nullopt);
        vs.terminals.push_back(std::move(ps));
    }

    if (c.obj_val.contains("sense_pins")) {
        parsed.run_vmin_signoff = true;
        for (const auto& sp : get(c, "sense_pins", Kind::Array).arr_val) {
            fields(sp, {"ref", "pin", "current_a", "max_sense_mohm", "kelvin_reference"});
            VminPinSpec ps;
            ps.ref = name_of(sp, "ref");
            ps.pin = name_of(sp, "pin");
            ps.current_a = sp.obj_val.contains("current_a")
                               ? get(sp, "current_a", Kind::Number).num_val
                               : 0.0;
            ps.is_sense = true;
            if (sp.obj_val.contains("max_sense_mohm")) {
                ps.max_sense_mohm = finite_nonneg_number(sp, "max_sense_mohm");
            }
            if (sp.obj_val.contains("kelvin_reference")) {
                ps.kelvin_reference = parse_pad_ref(get(sp, "kelvin_reference", Kind::Object));
            }
            balance -= ps.current_a;
            add(ps.ref, ps.pin, ps.current_a, std::nullopt);
            vs.terminals.push_back(std::move(ps));
        }
    }

    // The fixed pad supplies the balance. Report that current with the imposed currents.
    add(vs.reference.ref, vs.reference.pin, balance, 0.0);
    if (has_part_vmin_cache) parsed.run_vmin_signoff = true;
    return parsed;
}

void set_power(ThermalDcBoard& board, const Value& c, std::ostream& json) {
    std::map<std::string, double> overrides;
    if (c.obj_val.contains("power_w")) {
        for (const auto& [ref, w] : get(c, "power_w", Kind::Object).obj_val) {
            identifier(ref);
            if (w.kind != Kind::Number || w.num_val < 0)
                throw std::invalid_argument("invalid watts for " + ref);
            overrides.emplace(ref, w.num_val);
        }
    }

    json << "\"loads\":[";
    std::set<std::string> seen;
    auto resolve = [&](const std::string& ref, std::optional<double> board_w) {
        if (!seen.empty()) json << ',';
        if (!seen.insert(ref).second) throw std::invalid_argument("duplicate heat source " + ref);
        const auto it = overrides.find(ref);
        const auto stored = board.load_inputs.find(ref);
        PowerInputs inputs;
        if (stored != board.load_inputs.end()) inputs = stored->second;
        else inputs.caller_w = board_w;
        const bool specified = it != overrides.end();
        inputs.case_w = specified ? std::optional<double>{it->second} : std::nullopt;
        const auto load = resolve_operating_power(ref, std::move(inputs));
        const auto watts = load.watts.value();
        const auto source = stored == board.load_inputs.end() && !specified ? "board" : load.source;
        json << "{\"ref\":" << std::quoted(identifier(ref)) << ",\"power_w\":" << watts
             << ",\"source\":" << std::quoted(source)
             << ",\"operating_power\":" << operating_power_json(load) << ",\"case_w\":";
        if (specified) json << it->second;
        else json << "null";
        json << ",\"board_w\":";
        if (board_w) json << *board_w;
        else json << "null";
        json << '}';
        return watts;
    };

    for (auto& h : board.heat_sources) h.power_w = resolve(h.ref, h.power_w);
    // An unfitted part still has pads. Never use those pads to create device heat.
    for (const auto& [ref, inputs] : board.load_inputs)
        if (inputs.footprint.dnp && !seen.contains(ref)) resolve(ref, std::nullopt);
    for (const auto& entry : overrides) {
        const auto& ref = entry.first;
        if (seen.contains(ref)) continue;
        PartHeatSource source;
        source.ref = ref;
        source.power_w = resolve(ref, std::nullopt);
        for (const auto& pad : board.pads) {
            if (pad.ref != ref) continue;
            if (source.footprint_um.empty()) source.layer = pad.layer;
            source.footprint_um.add(pad.shape_um.bbox());
        }
        if (source.footprint_um.empty()) throw std::invalid_argument("no pads for " + ref);
        board.heat_sources.push_back(source);
    }
    json << "],";
}

std::string escape(std::string_view s) {
    std::string text;
    for (char ch : s) {
        if (ch == '&') text += "&amp;";
        else if (ch == '<') text += "&lt;";
        else if (ch == '>') text += "&gt;";
        else text += ch;
    }
    return text;
}

// Whole microamperes times a factor in thousandths give exact nanoamperes.
// Keep the result within the 15 significant digits of the DC report.
constexpr std::int64_t max_current_ua = 999'999'999'999;

std::int64_t microamps(double amps) {
    const auto ua = std::round(amps * 1e6);
    if (ua > max_current_ua || ua / 1e6 != amps)
        throw std::invalid_argument("current_limits requires whole microamperes below 1 MA");
    return static_cast<std::int64_t>(ua);
}

struct CurrentCheck {
    std::string ref;
    std::string kind;
    std::optional<double> ambient_c, duration_s, min_temp_c, max_temp_c, max_duration_s;
    bool continuous = false;
    std::optional<double> derating_permille;
    std::int64_t demand_na = 0;
    std::optional<std::int64_t> limit_na;
    std::string reason;
};

bool missing(const Value& v, const char* key) {
    const auto it = v.obj_val.find(key);
    return it == v.obj_val.end() || it->second.kind == Kind::Null;
}

std::optional<double> optional_number(const Value& v, const char* key) {
    if (missing(v, key)) return std::nullopt;
    return get(v, key, Kind::Number).num_val;
}

std::vector<CurrentCheck> check_current_limits(const Value& c, const VminCaseSpec& spec) {
    if (!c.obj_val.contains("current_limits")) {
        if (c.obj_val.contains("duration_s")) throw std::invalid_argument("duration_s requires current_limits");
        return {};
    }
    const auto& devices = get(c, "current_limits", Kind::Array).arr_val;
    if (devices.empty()) throw std::invalid_argument("empty current_limits");

    // Count each sink once. Neither positive injections nor the reference balance reduce demand.
    std::int64_t demand_ua = 0;
    for (const auto& pin : spec.terminals) {
        if (pin.current_a >= 0) continue;
        demand_ua += microamps(-pin.current_a);
        if (demand_ua > max_current_ua) throw std::invalid_argument("load demand must be below 1 MA");
    }
    const auto duration = optional_number(c, "duration_s");
    if (duration && *duration <= 0) throw std::invalid_argument("invalid duration_s");
    std::vector<CurrentCheck> rows;
    for (const auto& device : devices) {
        fields(device, {"ref", "kind", "limit_a", "qualification", "min_temp_c", "max_temp_c",
                        "continuous", "max_duration_s", "derating_permille"});
        auto& row = rows.emplace_back();
        row.ref = name_of(device, "ref");
        row.kind = name_of(device, "kind");
        if (row.kind != "regulator" && row.kind != "fuse_hold")
            throw std::invalid_argument("invalid current limit kind " + row.kind);
        row.demand_na = demand_ua * 1000;
        row.ambient_c = spec.ambient_c;
        row.duration_s = duration;
        row.min_temp_c = optional_number(device, "min_temp_c");
        row.max_temp_c = optional_number(device, "max_temp_c");
        row.max_duration_s = optional_number(device, "max_duration_s");
        row.continuous = !missing(device, "continuous") && get(device, "continuous", Kind::Bool).bool_val;
        if (row.continuous && row.max_duration_s)
            throw std::invalid_argument("continuous conflicts with max_duration_s");
        row.derating_permille = optional_number(device, "derating_permille");
        if (row.derating_permille) {
            const auto factor = *row.derating_permille;
            if (factor < 0 || factor > 1000 || std::trunc(factor) != factor)
                throw std::invalid_argument("derating_permille must be an integer from 0 to 1000");
        }
        const auto limit = optional_number(device, "limit_a");
        if (missing(device, "qualification") ||
            parse_part_value_qualification(name_of(device, "qualification")) != PartValueQualification::MinGuaranteed)
            row.reason = "no guaranteed minimum";
        else if (!limit || *limit < 0)
            row.reason = "missing or invalid limit";
        else if (!row.ambient_c || !row.min_temp_c || !row.max_temp_c ||
                 *row.ambient_c < *row.min_temp_c || *row.ambient_c > *row.max_temp_c)
            row.reason = "temperature outside the known range or missing data";
        else if (!row.continuous && (!duration || !row.max_duration_s || *duration > *row.max_duration_s))
            row.reason = "duration outside the known range or missing data";
        else if (!row.derating_permille && (row.kind == "fuse_hold" || device.obj_val.contains("derating_permille")))
            row.reason = "missing current derating factor";
        else
            row.limit_na = microamps(*limit) * static_cast<std::int64_t>(row.derating_permille.value_or(1000));
    }
    return rows;
}

void report_current_checks(const std::vector<CurrentCheck>& rows, std::ostream& json, std::ostream* html) {
    if (rows.empty()) return;
    json << ",\"current_limits\":[";
    for (const auto& row : rows) {
        if (&row != &rows.front()) json << ',';
        const auto status = !row.limit_na ? "unknown" : (*row.limit_na >= row.demand_na ? "pass" : "fail");
        json << "{\"ref\":" << std::quoted(row.ref) << ",\"kind\":" << std::quoted(row.kind)
             << ",\"status\":\"" << status << "\",\"reason\":" << std::quoted(row.reason)
             << ",\"continuous\":" << (row.continuous ? "true" : "false");
        auto number = [&](const char* key, std::optional<double> value) {
            json << ",\"" << key << "\":";
            if (value) json << *value;
            else json << "null";
        };
        number("ambient_c", row.ambient_c);
        number("min_temp_c", row.min_temp_c);
        number("max_temp_c", row.max_temp_c);
        number("duration_s", row.duration_s);
        number("max_duration_s", row.max_duration_s);
        number("derating_permille", row.derating_permille);
        const double demand = static_cast<double>(row.demand_na) / 1e9;
        number("demand_a", demand);
        std::optional<double> limit, margin;
        if (row.limit_na) {
            limit = static_cast<double>(*row.limit_na) / 1e9;
            margin = static_cast<double>(*row.limit_na - row.demand_na) / 1e9;
        }
        number("limit_a", limit);
        number("margin_a", margin);
        json << '}';
        if (html) {
            const auto precision = html->precision(15);
            *html << "<p>" << escape(row.ref) << " (" << row.kind << ") " << status
                  << " · demand " << demand << " A";
            if (row.ambient_c) *html << " at " << *row.ambient_c << " °C";
            if (row.duration_s) *html << " for " << *row.duration_s << " s";
            if (limit) *html << " · limit " << *limit << " A · margin " << *margin << " A";
            else *html << " · " << row.reason;
            *html << "</p>";
            html->precision(precision);
        }
    }
    json << ']';
}

// Both faces use the same scale. Combine adjacent cells with the same colour.
// The current map also shows each via of the case net. A red outline is a via above its limit.
void panel(std::ostream& html, const ThermalDcReport& result, const ViaCurrentReport& vias,
           int layer, bool thermal, double low, double high) {
    const auto& grid = result.assumptions;
    const auto& dc = result.dc_results.front();
    const auto& th = result.thermal_result;
    const auto& values = thermal ? th.cell_temp_c : dc.cell_linear_a_mm;
    const auto plane = static_cast<std::size_t>(grid.nx) * grid.ny;
    const auto start = plane * layer;
    const auto unit = thermal ? " C" : " A/mm";
    html << "<figure><figcaption>" << escape(grid.layer_names[layer])
         << (thermal ? " temperature" : " current") << " · " << low << " to " << high << unit
         << "<br>" << grid.dx_um << " × " << grid.dy_um << " µm · " << label
         << "</figcaption><svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 "
         << grid.nx << ' ' << grid.ny * grid.dy_um / grid.dx_um << "\"><g transform=\"scale(1 "
         << grid.dy_um / grid.dx_um << ")\">";
    auto colour = [&](std::size_t i) {
        if (thermal ? (!th.in_board.empty() && !th.in_board[i]) : !dc.cell_active[start + i])
            return -1;
        const double fraction = high > low ? (values[start + i] - low) / (high - low) : 0;
        return static_cast<int>(std::clamp(fraction, 0.0, 1.0) * 63);
    };
    for (int y = 0; y < grid.ny; ++y) {
        const auto row = static_cast<std::size_t>(y) * grid.nx;
        for (int x = 0; x < grid.nx;) {
            const int begin = x;
            const int level = colour(row + x++);
            while (x < grid.nx && colour(row + x) == level) ++x;
            if (level < 0) continue;
            html << "<path fill=\"hsl(" << 240 - 240 * level / 63 << ",85%,48%)\" d=\"M"
                 << begin << ' ' << y << 'h' << x - begin << "v1H" << begin << "Z\"/>";
        }
    }
    if (!thermal) {
        for (const auto& row : vias.vias) {
            const auto& via = row.via;
            if (layer < via.top_layer || layer > via.bot_layer) continue;
            const double radius = 0.5 * std::max(via.diameter_um, via.drill_um);
            html << "<ellipse cx=\"" << (via.pos_um.x - grid.domain_um.x0) / grid.dx_um
                 << "\" cy=\"" << (via.pos_um.y - grid.domain_um.y0) / grid.dy_um
                 << "\" rx=\"" << radius / grid.dx_um << "\" ry=\"" << radius / grid.dy_um
                 << "\" fill=\"none\" stroke=\""
                 << (row.status == ViaCurrentStatus::AboveLimit ? "#d00000" : "#ffffff")
                 << "\" vector-effect=\"non-scaling-stroke\"><title>" << escape(via.id) << " · "
                 << via.current_a << " A · " << via_current_status_text(row.status)
                 << "</title></ellipse>";
        }
    }
    html << "</g></svg></figure>";
}

void report_case(const ThermalDcBoard& board, const ThermalDcReport& result,
                 const Limits& limits, std::string_view name,
                 const std::vector<CurrentCheck>& current_checks,
                 const VminCaseSignoffResult* vmin,
                 const std::vector<ViaCurrentReport>& via_currents,
                 const ZoneFillCheckReport& zone_fill_check,
                 std::ostream& json, std::ostream* html) {
    const auto& dc = result.dc_results.at(0);
    const auto& grid = result.assumptions;
    const auto plane = static_cast<std::size_t>(grid.nx) * grid.ny;
    Limits areas{};
    std::size_t peak = dc.cell_active.size();
    for (std::size_t i = 0; i < dc.cell_active.size(); ++i) {
        if (!dc.cell_active[i]) continue;
        const auto value = dc.cell_linear_a_mm[i];
        if (!std::isfinite(value)) throw std::runtime_error("invalid linear density");
        if (peak == dc.cell_active.size() || value > dc.cell_linear_a_mm[peak]) peak = i;
        for (std::size_t j = 0; j < limits.size(); ++j)
            if (value > limits[j]) areas[j] += dc.cell_copper_mm2[i];
    }
    const double maximum = dc.cell_linear_a_mm.at(peak);
    const double x = grid.domain_um.x0 + (static_cast<double>(peak % grid.nx) + 0.5) * grid.dx_um;
    const double y = grid.domain_um.y0 + (static_cast<double>((peak % plane) / grid.nx) + 0.5) * grid.dy_um;
    const auto& layer = grid.layer_names.at(peak / plane);
    const auto& hot = grid.layer_names.at(result.hottest_layer);
    json << "\"net\":" << std::quoted(dc.net) << ",\"drop_mv\":" << dc.delta_v_v * 1000
         << ",\"loss_w\":" << dc.total_joule_w << ",\"parts_w\":" << result.q_parts_w
         << ",\"ambient_c\":" << grid.ambient_c << ",\"via_plating_um\":" << grid.via_plating_um
         << ",\"film_top_w_m2k\":" << grid.film_coeff_top_w_m2k
         << ",\"film_bottom_w_m2k\":" << grid.film_coeff_bot_w_m2k << ",\"terminals\":[";
    for (std::size_t i = 0; i < dc.pads.size(); ++i) {
        const auto& pad = dc.pads[i];
        if (i) json << ',';
        json << "{\"ref\":" << std::quoted(pad.ref) << ",\"pin\":" << std::quoted(pad.pin)
             << ",\"current_a\":" << pad.current_a << ",\"voltage_v\":" << pad.voltage_v
             << ",\"source\":\"" << (board.pad_currents[i].fixed_voltage_v ? "reference" : "case") << "\"";
        if (pad.pad_count > 1) {
            json << ",\"pad_count\":" << pad.pad_count << ",\"pads\":[";
            for (std::size_t k = 0; k < pad.pad_shares.size(); ++k) {
                const auto& sh = pad.pad_shares[k];
                if (k) json << ',';
                const auto& lname = grid.layer_names.at(static_cast<std::size_t>(sh.layer));
                json << "{\"layer\":" << std::quoted(lname)
                     << ",\"x_um\":" << sh.center_um.x
                     << ",\"y_um\":" << sh.center_um.y
                     << ",\"current_a\":" << sh.current_a
                     << ",\"voltage_v\":" << sh.voltage_v << '}';
            }
            json << ']';
        }
        json << '}';
    }
    json << ']';
    if (!dc.assumptions.multi_pad_terminal_assumption.empty()) {
        json << ",\"multi_pad_terminal_assumption\":"
             << std::quoted(dc.assumptions.multi_pad_terminal_assumption);
    }
    json << ",\"thresholds\":[";
    for (std::size_t j = 0; j < limits.size(); ++j) {
        if (j) json << ',';
        json << "{\"a_mm\":" << limits[j] << ",\"area_above_mm2\":" << areas[j] << '}';
    }
    json << "],\"layers\":[";
    auto copper = [&](std::size_t l) {
        json << ",\"copper_um\":" << grid.layer_thickness_um.at(l)
             << ",\"copper_source\":" << std::quoted(thickness_source_name(board.stackup.layer_thickness_source.at(l)));
    };
    for (int l = 0; l < grid.num_layers; ++l) {
        if (l) json << ',';
        json << "{\"name\":" << std::quoted(identifier(grid.layer_names.at(l)));
        copper(l);
        json << '}';
    }
    auto location = [&](std::size_t l, double px, double py) {
        copper(l);
        json << ",\"layer\":" << std::quoted(grid.layer_names.at(l)) << ",\"x_um\":" << px << ",\"y_um\":" << py
             << ",\"dx_um\":" << grid.dx_um << ",\"dy_um\":" << grid.dy_um
             << ",\"disclaimer\":\"" << label << "\"}";
    };
    json << "],\"peak_current\":{\"a_mm\":" << maximum;
    location(peak / plane, x, y);
    json << ",\"peak_temperature\":{\"temp_c\":" << result.max_temp_c;
    location(result.hottest_layer, result.hottest_pos_um.x, result.hottest_pos_um.y);
    json << ",\"via_currents\":" << format_via_current_list_json(via_currents);
    if (vmin != nullptr) {
        json << ",\"vmin_signoff\":" << format_vmin_signoff_json(*vmin);
    }
    json << ",\"zone_fill_check\":" << zone_fill_check.to_json();
    if (html) *html << "<section><h2>" << escape(name) << " · " << escape(dc.net) << "</h2>";
    report_current_checks(current_checks, json, html);
    json << '}';
    if (!html) return;
    *html << "<p>"
          << dc.delta_v_v * 1000 << " mV drop · " << dc.total_joule_w << " W loss</p>";
    for (const auto& warning : zone_fill_check.warning_messages()) {
        *html << "<p><strong>Zone fill warning:</strong> " << escape(warning) << "</p>";
    }
    *html << "<p>Peak " << maximum << " A/mm on " << escape(layer) << " at (" << x << ", " << y
          << ") µm · " << result.max_temp_c << " C on " << escape(hot) << " at ("
          << result.hottest_pos_um.x << ", " << result.hottest_pos_um.y << ") µm<br>"
          << grid.dx_um << " × " << grid.dy_um << " µm · " << label << "</p>";
    for (std::size_t j = 0; j < limits.size(); ++j)
        *html << "<p>" << areas[j] << " mm² above " << limits[j] << " A/mm</p>";
    *html << "<p>Ambient " << grid.ambient_c << " C · via plating " << grid.via_plating_um
          << " µm · top and bottom film coefficients " << grid.film_coeff_top_w_m2k << " and "
          << grid.film_coeff_bot_w_m2k << " W/(m² K)</p><ul>";
    for (int l = 0; l < grid.num_layers; ++l)
        *html << "<li>" << escape(grid.layer_names[l]) << " · " << grid.layer_thickness_um[l]
              << " µm copper (" << thickness_source_name(board.stackup.layer_thickness_source[l]) << ")</li>";
    *html << "</ul>";
    if (!dc.assumptions.multi_pad_terminal_assumption.empty()) {
        *html << "<p>" << escape(dc.assumptions.multi_pad_terminal_assumption) << "</p>"
              << "<table><thead><tr><th>Terminal</th><th>Source</th><th>Pads</th><th>Total I (A)</th>"
              << "<th>V (V)</th><th>Pad layer</th><th>Pad (x, y) µm</th><th>Pad I (A)</th></tr></thead><tbody>";
        for (std::size_t i = 0; i < dc.pads.size(); ++i) {
            const auto& pad = dc.pads[i];
            if (pad.pad_count <= 1) continue;
            const char* src = board.pad_currents[i].fixed_voltage_v ? "reference" : "case";
            for (const auto& sh : pad.pad_shares) {
                const auto& lname = grid.layer_names.at(static_cast<std::size_t>(sh.layer));
                *html << "<tr><td>" << escape(pad.ref + "-" + pad.pin) << "</td><td>" << src
                      << "</td><td>" << pad.pad_count << "</td><td>" << pad.current_a
                      << "</td><td>" << pad.voltage_v << "</td><td>" << escape(lname)
                      << "</td><td>(" << sh.center_um.x << ", " << sh.center_um.y << ")</td><td>"
                      << sh.current_a << "</td></tr>";
            }
        }
        *html << "</tbody></table>";
    }
    *html << "<div>";
    for (bool thermal : {false, true}) {
        for (int l = 0; l < grid.num_layers; ++l) {
            if (l != 0 && l != grid.num_layers - 1) continue;
            panel(*html, result, via_currents.front(), l, thermal, thermal ? result.min_temp_c : 0,
                  thermal ? result.max_temp_c : maximum);
        }
    }
    *html << "</div>";
    for (const auto& vias : via_currents) *html << render_via_current_html(vias);
    if (vmin != nullptr) {
        *html << render_vmin_signoff_html(*vmin);
    }
    *html << "</section>";
}

// A bit identifies one connection or latch. The complete word is the state key.
using Bits = std::uint64_t;
using Names = std::map<std::string, Bits>;

struct Conditions {
    Bits mask = 0;
    Bits value = 0;
    bool matches(Bits state) const { return (state & mask) == value; }
};

Conditions conditions(const Value& obj, const char* key, const Names& names) {
    Conditions result;
    for (const auto& [name, value] : get(obj, key, Kind::Object).obj_val) {
        const auto bit = names.find(name);
        if (bit == names.end() || value.kind != Kind::Bool)
            throw std::invalid_argument(std::string("Invalid Boolean in ") + key + " for " + name);
        result.mask |= bit->second;
        if (value.bool_val) result.value |= bit->second;
    }
    return result;
}

void reject_memory(const Value& obj) {
    for (const char* key : {"memory", "memory_effects", "hysteresis"})
        if (obj.obj_val.contains(key))
            throw UnsupportedSupplyMemory("Only Boolean latches can retain a value between events.");
}

struct SupplyEvent {
    std::string name;
    Conditions before;
    Conditions after;
};

std::int64_t strap_integer(const Value& v, const char* key, std::int64_t low, std::int64_t high) {
    if (!v.is_int || v.int_val < low || v.int_val > high)
        throw std::invalid_argument(std::string("Invalid integer for ") + key);
    return v.int_val;
}

std::optional<StrapRange> strap_range(const Value& v, const char* key, std::int64_t low, std::int64_t high) {
    if (!v.obj_val.contains(key)) return std::nullopt;
    const auto& pair = get(v, key, Kind::Array).arr_val;
    if (pair.size() != 2) throw std::invalid_argument(std::string("Specify two bounds for ") + key);
    const auto first = strap_integer(pair[0], key, low, high);
    return StrapRange{first, strap_integer(pair[1], key, first, high)};
}

StrapOutput strap_output(const Value& driver, const char* key) {
    if (!driver.obj_val.contains(key)) return {};
    const auto& v = get(driver, key, Kind::Object);
    if (v.obj_val.contains("high_z")) {
        fields(v, {"high_z"});
        return {get(v, "high_z", Kind::Bool).bool_val, {}, {}};
    }
    fields(v, {"uv", "ohm"});
    return {false, strap_range(v, "uv", -100'000'000, 100'000'000), strap_range(v, "ohm", 1, 1'000'000'000)};
}

BootStrap parse_boot_strap(const Value& v) {
    fields(v, {"input", "supply", "reference", "variant", "event", "required", "source", "sample_us",
               "supply_uv", "operating_uv", "valid_from_us", "vil_uv", "vih_uv", "leakage_na",
               "pulls", "internal", "drivers"});
    BootStrap s;
    s.input = parse_pad_ref(get(v, "input", Kind::Object));
    if (v.obj_val.contains("supply")) s.supply = parse_pad_ref(get(v, "supply", Kind::Object));
    if (v.obj_val.contains("reference")) s.reference = parse_pad_ref(get(v, "reference", Kind::Object));
    if (v.obj_val.contains("variant")) {
        s.variant = get(v, "variant", Kind::String).str_val;
        if (!s.variant.empty()) identifier(s.variant);
    }
    if (v.obj_val.contains("event")) s.event = name_of(v, "event");
    if (v.obj_val.contains("source")) s.source = name_of(v, "source");
    if (v.obj_val.contains("required")) {
        s.required = name_of(v, "required");
        if (s.required != "high" && s.required != "low") throw std::invalid_argument("Use high or low for required.");
    }
    s.sample_us = strap_range(v, "sample_us", -1'000'000'000, 1'000'000'000);
    s.supply_uv = strap_range(v, "supply_uv", 0, 100'000'000);
    s.operating_uv = strap_range(v, "operating_uv", 1, 100'000'000);
    s.leakage_na = strap_range(v, "leakage_na", -1'000'000'000, 1'000'000'000);
    if (v.obj_val.contains("valid_from_us"))
        s.valid_from_us = strap_integer(v.obj_val.at("valid_from_us"), "valid_from_us", -1'000'000'000, 1'000'000'000);
    if (v.obj_val.contains("vil_uv")) s.vil_uv = strap_integer(v.obj_val.at("vil_uv"), "vil_uv", 0, 100'000'000);
    if (v.obj_val.contains("vih_uv")) s.vih_uv = strap_integer(v.obj_val.at("vih_uv"), "vih_uv", 0, 100'000'000);
    if (s.vil_uv && s.vih_uv && *s.vil_uv >= *s.vih_uv) throw std::invalid_argument("VIL must be below VIH.");
    if (v.obj_val.contains("pulls")) {
        for (const auto& p : get(v, "pulls", Kind::Array).arr_val) {
            fields(p, {"ref", "ohm"});
            s.pulls.push_back({name_of(p, "ref"), strap_range(p, "ohm", 1, 1'000'000'000)});
        }
    }
    s.internal_declared = v.obj_val.contains("internal");
    if (s.internal_declared) {
        for (const auto& p : get(v, "internal", Kind::Array).arr_val) {
            fields(p, {"to", "ohm"});
            const auto& to = name_of(p, "to");
            if (to != "supply" && to != "reference") throw std::invalid_argument("Unknown internal pull rail.");
            s.internal.push_back({to, strap_range(p, "ohm", 1, 1'000'000'000)});
        }
    }
    if (v.obj_val.contains("drivers")) {
        for (const auto& d : get(v, "drivers", Kind::Array).arr_val) {
            fields(d, {"pad", "initial", "change"});
            StrapDriver driver;
            driver.pad = parse_pad_ref(get(d, "pad", Kind::Object));
            driver.initial = strap_output(d, "initial");
            if (d.obj_val.contains("change")) {
                const auto& change = get(d, "change", Kind::Object);
                fields(change, {"event", "us", "after"});
                driver.event = name_of(change, "event");
                driver.change_us = strap_range(change, "us", -1'000'000'000, 1'000'000'000);
                driver.after = strap_output(change, "after");
            }
            s.drivers.push_back(std::move(driver));
        }
    }
    return s;
}

struct SupplyProfile {
    std::string name;
    Conditions when;
    std::vector<PinVoltageCheckResult> pins;
    std::vector<BootReport> straps;
    std::vector<ProtectionCheckReport> protection;

    bool passed() const {
        return pin_voltages_passed(pins) &&
               std::all_of(straps.begin(), straps.end(), [](const auto& r) { return r.passed; }) &&
               std::all_of(protection.begin(), protection.end(),
                           [](const auto& r) { return r.status == ProtectionStatus::Pass; });
    }
};

struct SupplyModel {
    Names names;
    Bits initial = 0;
    std::size_t limit = 4096;
    std::vector<SupplyEvent> events;
    std::vector<SupplyProfile> profiles;
};

SupplyModel read_supply_model(const Value& root, const KiCadPcb& pcb,
                              const std::vector<ProtectionCheckSpec>& protection, const std::string& project_path) {
    reject_memory(root);
    fields(root, {"schema_version", "sources", "latches", "events", "profiles", "state_limit"});
    if (get(root, "schema_version", Kind::Number).num_val != 1)
        throw std::invalid_argument("Use schema_version 1.");
    SupplyModel model;
    if (root.obj_val.contains("state_limit")) {
        const auto& limit = get(root, "state_limit", Kind::Number);
        if (!limit.is_int || limit.int_val < 1 || limit.int_val > 65536)
            throw std::invalid_argument("Use an integer from 1 to 65536 for state_limit.");
        model.limit = static_cast<std::size_t>(limit.int_val);
    }
    Names sources, latches;
    const auto declare = [&](const char* key, Names& group) {
        for (const auto& [name, value] : get(root, key, Kind::Object).obj_val) {
            if (model.names.size() == 64 || model.names.contains(identifier(name)))
                throw std::invalid_argument("Use a maximum of 64 different source and latch names.");
            if (value.kind != Kind::Bool) {
                if (std::string_view(key) == "latches") throw UnsupportedSupplyMemory("Use a Boolean for each latch.");
                throw std::invalid_argument("Use a Boolean for each source.");
            }
            const Bits bit = Bits{1} << model.names.size();
            model.names.emplace(name, bit);
            group.emplace(name, bit);
            if (value.bool_val) model.initial |= bit;
        }
    };
    declare("sources", sources);
    if (sources.empty()) throw std::invalid_argument("Specify at least one source.");
    if (root.obj_val.contains("latches")) declare("latches", latches);

    std::set<std::string> event_names;
    for (const auto& e : get(root, "events", Kind::Array).arr_val) {
        reject_memory(e);
        fields(e, {"name", "connect", "remove", "requires", "set"});
        SupplyEvent event;
        event.name = name_of(e, "name");
        const bool connect = e.obj_val.contains("connect");
        if (!event_names.insert(event.name).second || connect == e.obj_val.contains("remove"))
            throw std::invalid_argument("Give each event a unique name and one connect or remove action.");
        const auto& source = name_of(e, connect ? "connect" : "remove");
        if (!sources.contains(source)) throw std::invalid_argument("Unknown source " + source);
        const Bits bit = sources.at(source);
        if (e.obj_val.contains("requires")) event.before = conditions(e, "requires", model.names);
        if ((event.before.mask & bit) && ((event.before.value & bit) != 0) == connect)
            throw std::invalid_argument("The prerequisite prevents event " + event.name);
        event.before.mask |= bit;
        if (!connect) event.before.value |= bit;
        if (e.obj_val.contains("set")) event.after = conditions(e, "set", latches);
        event.after.mask |= bit;
        if (connect) event.after.value |= bit;
        model.events.push_back(std::move(event));
    }
    if (model.events.empty()) throw std::invalid_argument("Specify at least one event.");

    // The board and the limits of a profile do not change. Compute each result once.
    const auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    const auto audits = audit_protection_checks(pcb, protection);
    std::set<std::string> profile_names;
    std::map<std::string, AssemblyVariantReport> assemblies;
    std::optional<std::string> project;
    for (const auto& p : get(root, "profiles", Kind::Array).arr_val) {
        reject_memory(p);
        fields(p, {"name", "when", "pin_voltage_states", "protection_state", "boot_straps"});
        SupplyProfile profile;
        profile.name = name_of(p, "name");
        if (!profile_names.insert(profile.name).second)
            throw std::invalid_argument("Repeated profile " + profile.name);
        profile.when = conditions(p, "when", model.names);
        if (p.obj_val.contains("boot_straps")) {
            for (const auto& entry : get(p, "boot_straps", Kind::Array).arr_val) {
                const auto spec = parse_boot_strap(entry);
                if (!assemblies.contains(spec.variant)) {
                    AssemblyVariantOptions assembly;
                    assembly.variant = spec.variant;
                    if (!spec.variant.empty() && project_path.empty())
                        throw std::invalid_argument("Specify the project for the assembly variant.");
                    if (!spec.variant.empty() && !project) project = read_file(project_path);
                    // Base fit comes entirely from the board. Only named variants need the project.
                    assembly.project_json = spec.variant.empty() ? "{}" : *project;
                    assemblies.emplace(spec.variant, audit_assembly_variant(pcb, assembly));
                }
                profile.straps.push_back(check_boot_strap(pcb, assemblies.at(spec.variant), spec));
            }
            if (profile.straps.empty()) throw std::invalid_argument("Specify at least one boot strap.");
        }
        if (profile.straps.empty() || p.obj_val.contains("pin_voltage_states"))
            profile.pins = check_pin_voltages(board, parse_pin_voltage_states(get(p, "pin_voltage_states", Kind::Object)));
        if (!audits.empty() || p.obj_val.contains("protection_state")) {
            const auto& state = name_of(p, "protection_state");
            if (audits.empty()) throw std::invalid_argument("Use --plan for protection_state.");
            for (const auto& audit : audits) {
                const auto found = std::find_if(audit.states.begin(), audit.states.end(),
                                                [&](const auto& s) { return s.state == state; });
                if (found == audit.states.end())
                    throw std::invalid_argument("Missing protection state " + state + " in " + audit.name);
                profile.protection.push_back({audit.name, audit.source, found->status, audit.parts, {*found}});
            }
        }
        model.profiles.push_back(std::move(profile));
    }
    return model;
}

struct SupplyNode {
    Bits bits;
    std::size_t parent;
    std::string event;
};

const SupplyProfile& select_profile(const SupplyModel& model, Bits bits) {
    const SupplyProfile* match = nullptr;
    for (const auto& profile : model.profiles) {
        if (!profile.when.matches(bits)) continue;
        if (match) throw std::invalid_argument("Two profiles apply: " + match->name + " and " + profile.name);
        match = &profile;
    }
    if (!match) throw std::invalid_argument("No profile applies to a reachable state.");
    return *match;
}

}  // namespace

DcCaseReports check_supply_order(const KiCadPcb& pcb, std::string_view input, bool html,
                                 const std::vector<ProtectionCheckSpec>& protection, const std::string& project_path) {
    Value root;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(root, error)) throw std::invalid_argument(error);
    const auto model = read_supply_model(root, pcb, protection, project_path);
    std::vector<SupplyNode> queue{{model.initial, 0, {}}};
    std::map<Bits, std::size_t> ids{{model.initial, 0}};
    std::optional<std::size_t> first_bad;
    DcCaseReports result;
    std::ostringstream json, page;
    json.imbue(std::locale::classic());
    page.imbue(std::locale::classic());
    json << std::boolalpha << "{\"schema_version\":1,\"state_limit\":" << model.limit << ",\"states\":[";

    // The first path to each state is shortest. The event order in the file decides ties.
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const Bits bits = queue[i].bits;
        const auto& profile = select_profile(model, bits);
        std::vector<std::string> sequence;
        for (auto n = i; n != 0; n = queue[n].parent) sequence.push_back(queue[n].event);
        std::reverse(sequence.begin(), sequence.end());
        if (i) json << ',';
        json << "{\"id\":" << i << ",\"values\":{";
        bool comma = false;
        for (const auto& [name, bit] : model.names) {
            if (comma) json << ',';
            json << std::quoted(name) << ':' << ((bits & bit) != 0);
            comma = true;
        }
        json << "},\"profile\":" << std::quoted(profile.name) << ",\"sequence\":[";
        std::string path = "Initial state";
        for (std::size_t j = 0; j < sequence.size(); ++j) {
            json << (j ? "," : "") << std::quoted(sequence[j]);
            path += " -> " + sequence[j];
        }
        const bool passed = profile.passed();
        const auto title = "State " + std::to_string(i) + " (" + profile.name + ") " + path;
        if (!passed) {
            if (!first_bad) first_bad = i;
            result.warnings.push_back(title + " did not pass.");
        }
        json << ']';
        if (!profile.straps.empty()) {
            json << ",\"boot_straps\":[";
            for (std::size_t j = 0; j < profile.straps.size(); ++j)
                json << (j ? "," : "") << profile.straps[j].json;
            json << ']';
        }
        json << ",\"passed\":" << passed << ",\"pin_voltage_limits\":"
             << (profile.pins.empty() ? "null" : format_pin_voltage_json(profile.pins))
             << ",\"protection_checks\":" << format_protection_checks_json(profile.protection) << ",\"transitions\":{";
        if (html) {
            page << "<h2>" << escape(title) << (passed ? " PASS" : " FAIL") << "</h2>";
            if (!profile.pins.empty()) page << render_pin_voltage_html(profile.pins);
            for (const auto& strap : profile.straps) page << strap.html;
            if (!profile.protection.empty()) page << render_protection_checks_html(profile.protection);
        }

        // Keep the distinct successors at the limit. Do not expand them or count them as checked.
        comma = false;
        for (const auto& event : model.events) {
            if (!event.before.matches(bits)) continue;
            const Bits next = (bits & ~event.after.mask) | event.after.value;
            const auto [it, fresh] = ids.emplace(next, ids.size());
            if (fresh && queue.size() < model.limit) queue.push_back({next, i, event.name});
            if (comma) json << ',';
            json << std::quoted(event.name) << ':' << it->second;
            comma = true;
        }
        json << "}}";
    }
    const auto remaining = ids.size() - queue.size();
    const bool complete = remaining == 0;
    json << "],\"checked_states\":" << queue.size() << ",\"unexplored_states\":" << remaining
         << ",\"truncated\":" << !complete << ",\"complete\":" << complete
         << ",\"passed\":" << (complete && !first_bad)
         << ",\"first_bad_state\":" << (first_bad ? std::to_string(*first_bad) : "null") << "}\n";
    const std::string summary = complete ? "The search is complete." :
        "The state limit stopped the search. Unchecked states (minimum) = " + std::to_string(remaining) + ".";
    if (!complete) result.warnings.push_back(summary);
    if (html) {
        result.html = "<!doctype html><meta charset=\"utf-8\"><title>Supply order</title><h1>Supply order</h1><p>" +
                      summary + "</p>";
        if (first_bad) result.html += "<p>First state that did not pass = " + std::to_string(*first_bad) + ".</p>";
        result.html += page.str();
    }
    result.json = std::move(json).str();
    return result;
}

DcCaseReports simulate_dc_cases(
    const ThermalDcBoard& board,
    std::string_view input,
    bool html,
    const std::map<std::string, double>* part_vmin_by_ref,
    const KiCadPcb* source_pcb) {
    Value root;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(root, error)) throw std::invalid_argument(error);
    fields(root, {"schema_version", "grid_pitch_um", "thresholds_a_mm", "via_wall_um", "ambient_c", "cases",
                  "audit_pth", "strict_via_current", "copper_filled_vias"});
    if (get(root, "schema_version", Kind::Number).num_val != 1)
        throw std::invalid_argument("expected schema_version 1");
    ThermalDcOptions opt;
    opt.compute_bottlenecks = false;
    opt.named_dc_case = true;
    const bool strict = root.obj_val.contains("strict_via_current") &&
                        get(root, "strict_via_current", Kind::Bool).bool_val;
    const bool audit_pth = root.obj_val.contains("audit_pth") && get(root, "audit_pth", Kind::Bool).bool_val;
    opt.audit_pth = audit_pth || strict;
    bool strict_failed = false;
    std::vector<std::size_t> filled;
    if (root.obj_val.contains("copper_filled_vias")) {
        std::set<std::string> ids;
        for (const auto& value : get(root, "copper_filled_vias", Kind::Array).arr_val) {
            if (value.kind != Kind::String || !ids.insert(identifier(value.str_val)).second)
                throw std::invalid_argument("Expected unique via IDs in copper_filled_vias.");
        }
        std::set<std::string> found;
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            const auto& via = board.vias[i];
            const auto id = via.id.empty() ? "via_" + std::to_string(i) : via.id;
            if (!ids.contains(id)) continue;
            if (!found.insert(id).second) throw std::invalid_argument("The via ID is ambiguous.");
            filled.push_back(i);
        }
        if (filled.size() != ids.size())
            throw std::invalid_argument("Each copper fill ID must identify one via.");
    }
    if (root.obj_val.contains("grid_pitch_um"))
        opt.cell_size_um = get(root, "grid_pitch_um", Kind::Number).num_val;
    std::optional<double> root_via_wall_um;
    if (root.obj_val.contains("via_wall_um"))
        root_via_wall_um = finite_pos_number(root, "via_wall_um");
    std::optional<double> root_ambient_c;
    if (root.obj_val.contains("ambient_c")) {
        const double tc = get(root, "ambient_c", Kind::Number).num_val;
        if (!std::isfinite(tc) || tc < -55.0 || tc > 200.0)
            throw std::invalid_argument("invalid ambient_c");
        root_ambient_c = tc;
    }
    Limits limits{3.7, 7.0};
    if (root.obj_val.contains("thresholds_a_mm")) {
        const auto& pair = get(root, "thresholds_a_mm", Kind::Array).arr_val;
        if (pair.size() != 2 || pair[0].kind != Kind::Number || pair[1].kind != Kind::Number ||
            pair[0].num_val < 0 || pair[0].num_val >= pair[1].num_val)
            throw std::invalid_argument("expected two increasing non-negative thresholds");
        limits = {pair[0].num_val, pair[1].num_val};
    }
    const auto& cases = get(root, "cases", Kind::Array).arr_val;
    if (cases.empty()) throw std::invalid_argument("no DC cases");
    std::ostringstream json, page;
    json.imbue(std::locale::classic());
    page.imbue(std::locale::classic());
    json << std::setprecision(15) << "{\"schema_version\":1,\"cases\":[";
    if (html)
        page << "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>DC simulations</title>"
             << "<style>body{font:1rem system-ui;margin:2rem;color:#193247}div{display:grid;"
             << "grid-template-columns:repeat(2,minmax(0,1fr));gap:1rem}figure{margin:0}"
             << "svg{width:100%;max-height:55vh;background:#eef3f7;shape-rendering:crispEdges}"
             << "section{border-top:1px solid #abc}table{border-collapse:collapse;margin:1rem 0}"
             << "th,td{border:1px solid #ccc;padding:0.25rem 0.5rem}</style><h1>DC simulations</h1>"
             << "<p>Blue indicates the minimum. Red indicates the maximum. Grey indicates no data.</p>";
    const bool has_cache = (part_vmin_by_ref != nullptr && !part_vmin_by_ref->empty());
    std::set<std::string> names;
    std::vector<std::string> warnings;
    for (const auto& c : cases) {
        fields(c, {"name", "net", "reference", "terminals", "power_w",
                   "v_source_nom", "v_source_min", "v_min", "device_v_min",
                   "return_net", "include_return_drop", "return_reference", "return_terminals",
                   "via_wall_um", "ambient_c", "sense_pins", "max_sense_mohm",
                   "sense_current_threshold_a", "via_cluster_pitch_um",
                   "delta_t_c", "parallel_via_sharing_factor", "pin_voltage_states",
                   "current_limits", "duration_s"});
        const auto& name = name_of(c, "name");
        if (!names.empty()) json << ',';
        if (!names.insert(name).second) throw std::invalid_argument("duplicate case " + name);
        json << "{\"name\":" << std::quoted(name) << ',';
        try {
            // Only a pure pin case can skip the solver. Never discard partial DC data.
            if (c.obj_val.size() == 2 && c.obj_val.contains("pin_voltage_states")) {
                const auto checks = check_pin_voltages(
                    board, parse_pin_voltage_states(get(c, "pin_voltage_states", Kind::Object)));
                json << "\"ok\":true,\"passed\":" << (pin_voltages_passed(checks) ? "true" : "false")
                     << ",\"pin_voltage_limits\":" << format_pin_voltage_json(checks) << '}';
                if (html)
                    page << "<section><h2>" << escape(name) << "</h2>" << render_pin_voltage_html(checks)
                         << "</section>";
                continue;
            }
            auto copy = board;
            auto parsed = set_terminals(
                copy, c, name, opt.cell_size_um, root_via_wall_um, root_ambient_c, has_cache);
            parsed.vmin_spec.audit_pth = opt.audit_pth;
            parsed.vmin_spec.strict_via_current = strict;
            for (const auto i : filled) {
                auto& via = copy.vias[i];
                if (via.plating_um <= 0.0) via.plating_um = copy.materials.via_plating_um;
                via.filled = true;
                via.bore_fill_sigma_s_m = copy.materials.copper_sigma_20c_s_m;
                via.bore_fill_k_w_mk = copy.materials.copper_k_w_mk;
            }
            const auto current_checks = check_current_limits(c, parsed.vmin_spec);
            std::vector<std::string> checked_nets{parsed.vmin_spec.net};
            if (parsed.vmin_spec.include_return_drop && !parsed.vmin_spec.return_net.empty()) {
                checked_nets.push_back(parsed.vmin_spec.return_net);
            }
            const ZoneFillCheckReport zone_fill_check =
                source_pcb != nullptr ? check_zone_fills(*source_pcb, checked_nets)
                                      : check_zone_fills(copy, checked_nets);
            if (zone_fill_check.has_stale_fills()) {
                throw std::runtime_error(zone_fill_check.refusal_message());
            }
            for (const auto& w : zone_fill_check.warning_messages()) {
                warnings.push_back("case " + name + ": " + w);
            }
            set_power(copy, c, json);
            const auto result = solve_coupled_thermal_dc(copy, opt);
            if (!result.ok || !result.converged) {
                if (zone_fill_check.has_warnings() &&
                    result.error.find("no copper path") != std::string::npos) {
                    throw std::runtime_error(result.error + "; " + zone_fill_check.missing_fill_message());
                }
                throw std::runtime_error(result.error);
            }
            std::optional<VminCaseSignoffResult> vmin_res;
            if (parsed.run_vmin_signoff) {
                vmin_res = evaluate_vmin_signoff_case(
                    copy, parsed.vmin_spec, part_vmin_by_ref, &result);
                if (!vmin_res->ok) {
                    if (zone_fill_check.has_warnings() &&
                        vmin_res->error.find("no copper path") != std::string::npos) {
                        throw std::runtime_error(
                            vmin_res->error + "; " + zone_fill_check.missing_fill_message());
                    }
                    throw std::runtime_error(vmin_res->error);
                }
            }
            const auto via_currents =
                vmin_res ? vmin_res->via_currents
                         : std::vector{check_via_currents(copy.stackup, result.dc_results.at(0))};
            if (strict) {
                const bool pass = std::all_of(via_currents.begin(), via_currents.end(),
                                              [](const auto& v) { return v.passed(); });
                strict_failed |= !pass;
                json << "\"strict_via_current_passed\":" << (pass ? "true" : "false") << ',';
            }
            report_case(copy, result, limits, name, current_checks,
                        vmin_res ? &(*vmin_res) : nullptr, via_currents,
                        zone_fill_check, json, html ? &page : nullptr);
        } catch (const UnknownDcField& e) {
            throw UnknownDcField("case " + name + ": " + e.what());
        } catch (const std::exception& e) {
            throw std::runtime_error("case " + name + ": " + e.what());
        }
    }
    json << "]}\n";
    if (html) page << "</html>\n";
    return {json.str(), page.str(), std::move(warnings), strict_failed};
}
}  // namespace kr
