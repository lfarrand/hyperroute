// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "dc_cases.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "kr/thermal_dc.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {
using Value = detail::JsonValue;
using Kind = Value::Kind;
using Limits = std::array<double, 2>;
constexpr auto label = kThermalDcDisclaimer;

void fields(const Value& v, std::initializer_list<std::string_view> allowed) {
    if (v.kind != Kind::Object) throw std::invalid_argument("expected an object");
    for (const auto& [key, value] : v.obj_val)
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
            throw std::invalid_argument("unknown field " + key);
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

void set_terminals(ThermalDcBoard& board, const Value& c) {
    const auto& net = name_of(c, "net");
    const auto& ref = get(c, "reference", Kind::Object);
    fields(ref, {"ref", "pin"});
    const auto& terminals = get(c, "terminals", Kind::Array).arr_val;
    if (terminals.empty()) throw std::invalid_argument("no terminals");
    std::set<std::pair<std::string, std::string>> seen;
    board.pad_currents.clear();
    auto add = [&](const Value& pad, double amps, std::optional<double> voltage) {
        const auto& part = name_of(pad, "ref");
        const auto& pin = name_of(pad, "pin");
        if (!seen.emplace(part, pin).second)
            throw std::invalid_argument("duplicate pad " + part + "-" + pin);
        const auto count = std::count_if(board.pads.begin(), board.pads.end(), [&](const CopperPad& p) {
            return p.net == net && p.ref == part && p.pin == pin;
        });
        if (count != 1)
            throw std::invalid_argument("missing or ambiguous pad " + part + "-" + pin + " on " + net);
        board.pad_currents.push_back({net, part, pin, amps, voltage});
    };
    double balance = 0;
    for (const auto& t : terminals) {
        fields(t, {"ref", "pin", "current_a"});
        const double amps = get(t, "current_a", Kind::Number).num_val;
        balance -= amps;
        add(t, amps, std::nullopt);
    }
    // The fixed pad supplies the balance. Report that current with the imposed currents.
    add(ref, balance, 0.0);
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

// Both faces use the same scale. Combine adjacent cells with the same colour.
void panel(std::ostream& html, const ThermalDcReport& result, int layer, bool thermal,
           double low, double high) {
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
    html << "</g></svg></figure>";
}

void report_case(const ThermalDcBoard& board, const ThermalDcReport& result,
                 const Limits& limits, std::string_view name, std::ostream& json, std::ostream* html) {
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
             << ",\"source\":\"" << (board.pad_currents[i].fixed_voltage_v ? "reference" : "case") << "\"}";
    }
    json << "],\"thresholds\":[";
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
    json << '}';
    if (!html) return;
    *html << "<section><h2>" << escape(name) << " · " << escape(dc.net) << "</h2><p>"
          << dc.delta_v_v * 1000 << " mV drop · " << dc.total_joule_w << " W loss</p>"
          << "<p>Peak " << maximum << " A/mm on " << escape(layer) << " at (" << x << ", " << y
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
    *html << "</ul><div>";
    for (bool thermal : {false, true}) {
        for (int l = 0; l < grid.num_layers; ++l) {
            if (l != 0 && l != grid.num_layers - 1) continue;
            panel(*html, result, l, thermal, thermal ? result.min_temp_c : 0,
                  thermal ? result.max_temp_c : maximum);
        }
    }
    *html << "</div></section>";
}
}  // namespace

DcCaseReports simulate_dc_cases(const ThermalDcBoard& board, std::string_view input, bool html) {
    Value root;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(root, error)) throw std::invalid_argument(error);
    fields(root, {"schema_version", "grid_pitch_um", "thresholds_a_mm", "cases"});
    if (get(root, "schema_version", Kind::Number).num_val != 1)
        throw std::invalid_argument("expected schema_version 1");
    ThermalDcOptions opt;
    opt.compute_bottlenecks = false;
    opt.named_dc_case = true;
    if (root.obj_val.contains("grid_pitch_um"))
        opt.cell_size_um = get(root, "grid_pitch_um", Kind::Number).num_val;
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
             << "section{border-top:1px solid #abc}</style><h1>DC simulations</h1>"
             << "<p>Blue indicates the minimum. Red indicates the maximum. Grey indicates no data.</p>";
    std::set<std::string> names;
    for (const auto& c : cases) {
        fields(c, {"name", "net", "reference", "terminals", "power_w"});
        const auto& name = name_of(c, "name");
        if (!names.empty()) json << ',';
        if (!names.insert(name).second) throw std::invalid_argument("duplicate case " + name);
        json << "{\"name\":" << std::quoted(name) << ',';
        try {
            auto copy = board;
            set_terminals(copy, c);
            set_power(copy, c, json);
            const auto result = solve_coupled_thermal_dc(copy, opt);
            if (!result.ok || !result.converged) throw std::runtime_error(result.error);
            report_case(copy, result, limits, name, json, html ? &page : nullptr);
        } catch (const std::exception& e) {
            throw std::runtime_error("case " + name + ": " + e.what());
        }
    }
    json << "]}\n";
    if (html) page << "</html>\n";
    return {json.str(), page.str()};
}
}  // namespace kr
