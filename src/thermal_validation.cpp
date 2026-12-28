// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/thermal_validation.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <utility>

#include "strict_json.hpp"

namespace kr {

namespace {

using detail::JsonValue;
using detail::StrictJsonParser;

constexpr int kMinYear = 1950;
constexpr int kMaxYear = 2100;
constexpr double kUmPerMm = 1000.0;
constexpr double kMaxSurfaceResidualC = 1e-6;
constexpr double kMaxEnergyBalanceRelErr = 1e-4;

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num(double v, int prec = 6) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

bool read_file_text(const std::filesystem::path& path, std::string& out_text, std::string& out_error) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        out_error = "cannot open file: " + path.string();
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    out_text = ss.str();
    return true;
}

const JsonValue* find_key(const JsonValue& obj, const std::string& key) {
    if (obj.kind != JsonValue::Kind::Object) return nullptr;
    const auto it = obj.obj_val.find(key);
    return it == obj.obj_val.end() ? nullptr : &it->second;
}

bool req_string(const JsonValue& obj, const std::string& key, std::string& out, std::string& err) {
    const JsonValue* v = find_key(obj, key);
    if (!v || v->kind != JsonValue::Kind::String) {
        err = "missing or non-string field '" + key + "'";
        return false;
    }
    out = v->str_val;
    return true;
}

bool req_number(const JsonValue& obj, const std::string& key, double& out, std::string& err) {
    const JsonValue* v = find_key(obj, key);
    if (!v || v->kind != JsonValue::Kind::Number || !std::isfinite(v->num_val)) {
        err = "missing or non-numeric field '" + key + "'";
        return false;
    }
    out = v->num_val;
    return true;
}

bool req_int(const JsonValue& obj, const std::string& key, int low, int high,
             int& out, std::string& err) {
    double value = 0.0;
    if (!req_number(obj, key, value, err)) return false;
    if (std::trunc(value) != value || value < low || value > high) {
        err = "field '" + key + "' must be an integer from " + std::to_string(low) +
              " to " + std::to_string(high);
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool req_bool(const JsonValue& obj, const std::string& key, bool& out, std::string& err) {
    const JsonValue* v = find_key(obj, key);
    if (!v || v->kind != JsonValue::Kind::Bool) {
        err = "missing or non-boolean field '" + key + "'";
        return false;
    }
    out = v->bool_val;
    return true;
}

bool req_string_array(const JsonValue& obj, const std::string& key,
                      std::vector<std::string>& out, std::string& err) {
    const JsonValue* v = find_key(obj, key);
    if (!v || v->kind != JsonValue::Kind::Array) {
        err = "missing or non-array field '" + key + "'";
        return false;
    }
    out.clear();
    out.reserve(v->arr_val.size());
    for (const auto& item : v->arr_val) {
        if (item.kind != JsonValue::Kind::String) {
            err = "non-string element in array '" + key + "'";
            return false;
        }
        out.push_back(item.str_val);
    }
    return true;
}

bool req_number_array(const JsonValue& obj, const std::string& key,
                      std::vector<double>& out, std::string& err) {
    const JsonValue* v = find_key(obj, key);
    if (!v || v->kind != JsonValue::Kind::Array) {
        err = "missing or non-array field '" + key + "'";
        return false;
    }
    out.clear();
    out.reserve(v->arr_val.size());
    for (const auto& item : v->arr_val) {
        if (item.kind != JsonValue::Kind::Number || !std::isfinite(item.num_val)) {
            err = "non-numeric element in array '" + key + "'";
            return false;
        }
        out.push_back(item.num_val);
    }
    return true;
}

bool is_safe_relative_path(std::string rel) {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\' ||
        rel.find(':') != std::string::npos || rel.find('\0') != std::string::npos) {
        return false;
    }
    // Check both path separators on all platforms.
    std::replace(rel.begin(), rel.end(), '\\', '/');
    const std::filesystem::path p(rel);
    if (p.is_absolute() || p.has_root_path() || p.has_root_name() || p.has_root_directory()) {
        return false;
    }
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    return true;
}

bool parse_orientation(const std::string& s, BoardOrientation& out) {
    if (s == "vertical") {
        out = BoardOrientation::Vertical;
        return true;
    }
    if (s == "top_up") {
        out = BoardOrientation::TopUp;
        return true;
    }
    if (s == "top_down") {
        out = BoardOrientation::TopDown;
        return true;
    }
    return false;
}

Shape make_rect_pad_shape(double cx_um, double cy_um, double w_um, double h_um) {
    const double hw = 0.5 * w_um;
    const double hh = 0.5 * h_um;
    return Shape::polygon({
        {cx_um - hw, cy_um - hh},
        {cx_um + hw, cy_um - hh},
        {cx_um + hw, cy_um + hh},
        {cx_um - hw, cy_um + hh},
    });
}

bool parse_board_fixture(const JsonValue& root, ThermalValidationCaseSpec& spec, std::string& err) {
    if (root.kind != JsonValue::Kind::Object) {
        err = "board fixture must be a JSON object";
        return false;
    }
    std::string board_id;
    if (!req_string(root, "id", board_id, err)) return false;
    if (board_id != spec.id) {
        err = "board fixture id '" + board_id + "' does not match manifest id '" + spec.id + "'";
        return false;
    }

    // Domain
    const JsonValue* dom = find_key(root, "domain_mm");
    double width_mm = 0.0;
    double height_mm = 0.0;
    if (!dom || dom->kind != JsonValue::Kind::Object ||
        !req_number(*dom, "width", width_mm, err) ||
        !req_number(*dom, "height", height_mm, err) ||
        !(width_mm > 0.0) || !(height_mm > 0.0)) {
        if (err.empty()) err = "invalid domain_mm";
        return false;
    }
    spec.board.domain_um = Box{0.0, 0.0, width_mm * kUmPerMm, height_mm * kUmPerMm};

    // Stackup
    const JsonValue* stk = find_key(root, "stackup");
    if (!stk || stk->kind != JsonValue::Kind::Object) {
        err = "missing stackup object";
        return false;
    }
    if (!req_string_array(*stk, "layer_names", spec.board.stackup.layer_names, err) ||
        !req_number_array(*stk, "layer_thickness_um", spec.board.stackup.layer_thickness_um, err) ||
        !req_number_array(*stk, "dielectric_um", spec.board.stackup.dielectric_um, err)) {
        return false;
    }
    const std::size_t n_layers = spec.board.stackup.layer_thickness_um.size();
    if (n_layers == 0 || n_layers > std::numeric_limits<int>::max() ||
        spec.board.stackup.layer_names.size() != n_layers ||
        spec.board.stackup.dielectric_um.size() + 1 != n_layers) {
        err = "inconsistent stackup layer and dielectric counts";
        return false;
    }
    const int last_layer = static_cast<int>(n_layers) - 1;
    spec.board.stackup.layer_thickness_source.assign(n_layers, ThicknessSource::Stackup);

    // Materials
    const JsonValue* mat = find_key(root, "materials");
    if (!mat || mat->kind != JsonValue::Kind::Object) {
        err = "missing materials object";
        return false;
    }
    if (!req_number(*mat, "copper_k_w_mk", spec.board.materials.copper_k_w_mk, err) ||
        !req_number(*mat, "fr4_k_through_w_mk", spec.board.materials.fr4_k_through_w_mk, err) ||
        !req_number(*mat, "fr4_k_inplane_w_mk", spec.board.materials.fr4_k_inplane_w_mk, err) ||
        !req_number(*mat, "via_plating_um", spec.board.materials.via_plating_um, err) ||
        !req_number(*mat, "ambient_c", spec.board.materials.ambient_c, err)) {
        return false;
    }

    // Surface loss (Item 153 mandatory on every validation/plausibility board)
    const JsonValue* sl = find_key(root, "surface_loss");
    if (!sl || sl->kind != JsonValue::Kind::Object) {
        err = "missing surface_loss object";
        return false;
    }
    std::string orient_str;
    NaturalSurfaceLoss nsl;
    if (!req_string(*sl, "orientation", orient_str, err) ||
        !parse_orientation(orient_str, nsl.orientation) ||
        !req_number(*sl, "emissivity", nsl.emissivity, err) ||
        !req_number(*sl, "initial_rise_c", nsl.initial_rise_c, err)) {
        if (err.empty()) err = "invalid surface_loss orientation '" + orient_str + "'";
        return false;
    }
    spec.options.surface_loss = nsl;
    // Keep the relative heat imbalance below 1e-9 on the validation grids.
    spec.options.pcg_rtol = 1e-12;

    // Solver options
    const JsonValue* slv = find_key(root, "solver");
    if (!slv || slv->kind != JsonValue::Kind::Object) {
        err = "missing solver object";
        return false;
    }
    if (!req_number(*slv, "cell_size_um", spec.options.cell_size_um, err) ||
        !req_bool(*slv, "geometric_multigrid", spec.options.geometric_multigrid, err)) {
        return false;
    }

    // Pours (optional array)
    if (const JsonValue* pours = find_key(root, "pours")) {
        if (pours->kind != JsonValue::Kind::Array) {
            err = "pours must be an array";
            return false;
        }
        for (const auto& pj : pours->arr_val) {
            CopperPour pour;
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            std::string net;
            if (!req_int(pj, "layer", 0, last_layer, pour.layer, err) ||
                !req_string(pj, "net", net, err) ||
                !req_number(pj, "x0_mm", x0, err) ||
                !req_number(pj, "y0_mm", y0, err) ||
                !req_number(pj, "x1_mm", x1, err) ||
                !req_number(pj, "y1_mm", y1, err)) {
                return false;
            }
            pour.net = std::move(net);
            pour.outline_um = {
                {x0 * kUmPerMm, y0 * kUmPerMm},
                {x1 * kUmPerMm, y0 * kUmPerMm},
                {x1 * kUmPerMm, y1 * kUmPerMm},
                {x0 * kUmPerMm, y1 * kUmPerMm},
            };
            spec.board.pours.push_back(std::move(pour));
        }
    }

    // Tracks (optional array)
    if (const JsonValue* tracks = find_key(root, "tracks")) {
        if (tracks->kind != JsonValue::Kind::Array) {
            err = "tracks must be an array";
            return false;
        }
        for (const auto& tj : tracks->arr_val) {
            CopperTrack tr;
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            double w_mm = 0.0;
            std::string net;
            if (!req_int(tj, "layer", 0, last_layer, tr.layer, err) ||
                !req_string(tj, "net", net, err) ||
                !req_number(tj, "x0_mm", x0, err) ||
                !req_number(tj, "y0_mm", y0, err) ||
                !req_number(tj, "x1_mm", x1, err) ||
                !req_number(tj, "y1_mm", y1, err) ||
                !req_number(tj, "width_mm", w_mm, err)) {
                return false;
            }
            tr.net = std::move(net);
            tr.start_um = {x0 * kUmPerMm, y0 * kUmPerMm};
            tr.end_um = {x1 * kUmPerMm, y1 * kUmPerMm};
            tr.width_um = w_mm * kUmPerMm;
            spec.board.tracks.push_back(std::move(tr));
        }
    }

    // Vias (optional array)
    if (const JsonValue* vias = find_key(root, "vias")) {
        if (vias->kind != JsonValue::Kind::Array) {
            err = "vias must be an array";
            return false;
        }
        for (const auto& vj : vias->arr_val) {
            double x_mm = 0.0;
            double y_mm = 0.0;
            double drill_mm = 0.0;
            double dia_mm = 0.0;
            CopperVia via;
            std::string net;
            if (!req_string(vj, "net", net, err) ||
                !req_number(vj, "x_mm", x_mm, err) ||
                !req_number(vj, "y_mm", y_mm, err) ||
                !req_number(vj, "drill_mm", drill_mm, err) ||
                !req_number(vj, "diameter_mm", dia_mm, err) ||
                !req_int(vj, "top_layer", 0, last_layer, via.top_layer, err) ||
                !req_int(vj, "bot_layer", 0, last_layer, via.bot_layer, err)) {
                return false;
            }
            via.net = std::move(net);
            via.pos_um = {x_mm * kUmPerMm, y_mm * kUmPerMm};
            via.drill_um = drill_mm * kUmPerMm;
            via.diameter_um = dia_mm * kUmPerMm;
            spec.board.vias.push_back(std::move(via));
        }
    }

    // Components (Item 152 package nodes mandatory on every heated component)
    const JsonValue* comps = find_key(root, "components");
    if (!comps || comps->kind != JsonValue::Kind::Array || comps->arr_val.empty()) {
        err = "missing or empty components array";
        return false;
    }
    for (const auto& cj : comps->arr_val) {
        std::string ref;
        PartHeatSource hs;
        double x_mm = 0.0;
        double y_mm = 0.0;
        double bw_mm = 0.0;
        double bh_mm = 0.0;
        double power_w = 0.0;
        double theta_jb = 0.0;
        double theta_jc = 0.0;
        if (!req_string(cj, "ref", ref, err) ||
            !req_int(cj, "layer", 0, last_layer, hs.layer, err) ||
            !req_number(cj, "x_mm", x_mm, err) ||
            !req_number(cj, "y_mm", y_mm, err) ||
            !req_number(cj, "body_w_mm", bw_mm, err) ||
            !req_number(cj, "body_h_mm", bh_mm, err) ||
            !req_number(cj, "power_w", power_w, err) ||
            !req_number(cj, "theta_jb_c_per_w", theta_jb, err) ||
            !req_number(cj, "theta_jc_c_per_w", theta_jc, err)) {
            return false;
        }
        hs.ref = ref;
        hs.power_w = power_w;
        const double cx = x_mm * kUmPerMm;
        const double cy = y_mm * kUmPerMm;
        hs.footprint_um = Box{
            cx - 0.5 * bw_mm * kUmPerMm,
            cy - 0.5 * bh_mm * kUmPerMm,
            cx + 0.5 * bw_mm * kUmPerMm,
            cy + 0.5 * bh_mm * kUmPerMm,
        };
        hs.package.theta_jb_c_per_w = theta_jb;
        hs.package.theta_jc_c_per_w = theta_jc;
        if (!hs.package.valid()) {
            err = "invalid package thermal resistances for component '" + ref + "'";
            return false;
        }
        const JsonValue* pads = find_key(cj, "pads");
        if (!pads || pads->kind != JsonValue::Kind::Array || pads->arr_val.empty()) {
            err = "component '" + ref + "' must define at least one pad";
            return false;
        }
        for (const auto& pad_j : pads->arr_val) {
            std::string pin;
            std::string net;
            double dx_mm = 0.0;
            double dy_mm = 0.0;
            double pw_mm = 0.0;
            double ph_mm = 0.0;
            bool exposed = false;
            if (!req_string(pad_j, "pin", pin, err) ||
                !req_string(pad_j, "net", net, err) ||
                !req_number(pad_j, "dx_mm", dx_mm, err) ||
                !req_number(pad_j, "dy_mm", dy_mm, err) ||
                !req_number(pad_j, "w_mm", pw_mm, err) ||
                !req_number(pad_j, "h_mm", ph_mm, err) ||
                !req_bool(pad_j, "exposed", exposed, err)) {
                return false;
            }
            CopperPad pad;
            pad.ref = ref;
            pad.pin = pin;
            pad.net = std::move(net);
            pad.layer = hs.layer;
            const double px = cx + dx_mm * kUmPerMm;
            const double py = cy + dy_mm * kUmPerMm;
            pad.center_um = {px, py};
            pad.shape_um = make_rect_pad_shape(px, py, pw_mm * kUmPerMm, ph_mm * kUmPerMm);
            pad.exposed = exposed;
            if (exposed) hs.package.exposed_pins.push_back(pin);
            spec.board.pads.push_back(std::move(pad));
        }
        spec.board.heat_sources.push_back(std::move(hs));
    }

    // Probes
    const JsonValue* probes = find_key(root, "probes");
    if (!probes || probes->kind != JsonValue::Kind::Array || probes->arr_val.empty()) {
        err = "missing or empty probes array";
        return false;
    }
    for (const auto& pr : probes->arr_val) {
        ThermalValidationProbeSpec ps;
        if (!req_string(pr, "ref", ps.ref, err) ||
            !req_string(pr, "quantity", ps.quantity, err) ||
            !req_number(pr, "measured_c", ps.measured_c, err) ||
            !req_number(pr, "uncertainty_c", ps.uncertainty_c, err)) {
            return false;
        }
        if (ps.quantity != "junction_temp_c") {
            err = "unsupported probe quantity '" + ps.quantity + "'";
            return false;
        }
        spec.probes.push_back(std::move(ps));
    }
    return true;
}

void accumulate_aggregate(const std::vector<ThermalValidationCaseResult>& cases,
                          bool want_plausibility,
                          ThermalValidationAggregate& agg) {
    double sum_abs = 0.0;
    double sum_sq = 0.0;
    double sum_signed = 0.0;
    for (const auto& c : cases) {
        if (c.calibration_only) {
            if (!want_plausibility) ++agg.excluded_calibration_cases;
            continue;
        }
        if (c.plausibility_only != want_plausibility) {
            if (!want_plausibility && c.plausibility_only) ++agg.excluded_plausibility_cases;
            continue;
        }
        if (!c.converged || c.failed || c.oscillating) {
            ++agg.disqualified_runs;
            continue;
        }
        ++agg.case_count;
        for (const auto& p : c.probes) {
            const double abs_e = std::abs(p.signed_error_c);
            sum_abs += abs_e;
            sum_sq += p.signed_error_c * p.signed_error_c;
            sum_signed += p.signed_error_c;
            if (agg.probe_count == 0 || abs_e > agg.worst_abs_error_c) {
                agg.worst_abs_error_c = abs_e;
                agg.worst_signed_error_c = p.signed_error_c;
                agg.worst_case_id = c.id;
                agg.worst_probe_ref = p.ref;
            }
            ++agg.probe_count;
        }
    }
    if (agg.probe_count > 0) {
        const double inv = 1.0 / static_cast<double>(agg.probe_count);
        agg.mae_c = sum_abs * inv;
        agg.rmse_c = std::sqrt(sum_sq * inv);
        agg.mean_signed_error_c = sum_signed * inv;
    }
}

void write_aggregate_json(std::ostringstream& o, const ThermalValidationAggregate& a) {
    o << "{\n";
    o << "    \"case_count\": " << a.case_count << ",\n";
    o << "    \"probe_count\": " << a.probe_count << ",\n";
    o << "    \"excluded_calibration_cases\": " << a.excluded_calibration_cases << ",\n";
    o << "    \"excluded_plausibility_cases\": " << a.excluded_plausibility_cases << ",\n";
    o << "    \"disqualified_runs\": " << a.disqualified_runs << ",\n";
    o << "    \"worst_case_id\": " << (a.worst_case_id.empty() ? "null" : json_escape(a.worst_case_id)) << ",\n";
    o << "    \"worst_probe_ref\": " << (a.worst_probe_ref.empty() ? "null" : json_escape(a.worst_probe_ref)) << ",\n";
    o << "    \"worst_abs_error_c\": " << json_num(a.worst_abs_error_c, 4) << ",\n";
    o << "    \"worst_signed_error_c\": " << json_num(a.worst_signed_error_c, 4) << ",\n";
    o << "    \"mae_c\": " << json_num(a.mae_c, 4) << ",\n";
    o << "    \"rmse_c\": " << json_num(a.rmse_c, 4) << ",\n";
    o << "    \"mean_signed_error_c\": " << json_num(a.mean_signed_error_c, 4) << "\n";
    o << "  }";
}

}  // namespace

bool ThermalValidationProvenance::complete(std::string& out_error) const {
    if (authors.empty()) {
        out_error = "provenance missing authors";
        return false;
    }
    if (year < kMinYear || year > kMaxYear) {
        out_error = "provenance year out of range";
        return false;
    }
    if (title.empty() || publication.empty() || url_or_doc_id.empty()) {
        out_error = "provenance missing title, publication, or document identifier";
        return false;
    }
    if (pages.empty() || tables_and_figures.empty()) {
        out_error = "provenance missing pages or tables_and_figures";
        return false;
    }
    if (assumptions.empty()) {
        out_error = "provenance must record at least one explicit model assumption";
        return false;
    }
    return true;
}

bool load_thermal_validation_suite(
    const std::string& fixtures_dir,
    std::vector<ThermalValidationCaseSpec>& out_cases,
    std::string& out_error) {
    out_cases.clear();
    out_error.clear();

    const std::filesystem::path base(fixtures_dir);
    std::string manifest_text;
    if (!read_file_text(base / "PROVENANCE.json", manifest_text, out_error)) return false;

    JsonValue manifest;
    StrictJsonParser manifest_parser(manifest_text);
    if (!manifest_parser.parse(manifest, out_error)) {
        out_error = "invalid PROVENANCE.json: " + out_error;
        return false;
    }
    const JsonValue* cases_val = find_key(manifest, "cases");
    if (!cases_val || cases_val->kind != JsonValue::Kind::Array || cases_val->arr_val.empty()) {
        out_error = "PROVENANCE.json missing non-empty 'cases' array";
        return false;
    }

    for (const auto& entry : cases_val->arr_val) {
        ThermalValidationCaseSpec spec;
        std::string board_file;
        if (!req_string(entry, "id", spec.id, out_error) ||
            !req_string(entry, "title", spec.title, out_error) ||
            !req_string(entry, "category", spec.category, out_error) ||
            !req_bool(entry, "calibration_only", spec.calibration_only, out_error) ||
            !req_bool(entry, "plausibility_only", spec.plausibility_only, out_error) ||
            !req_string(entry, "board_file", board_file, out_error)) {
            return false;
        }
        if (spec.category == "measured_calibration") {
            if (!spec.calibration_only || spec.plausibility_only) {
                out_error = "case '" + spec.id + "' has inconsistent measured_calibration flags";
                return false;
            }
        } else if (spec.category == "measured_validation") {
            if (spec.calibration_only || spec.plausibility_only) {
                out_error = "case '" + spec.id + "' has inconsistent measured_validation flags";
                return false;
            }
        } else if (spec.category == "jedec_plausibility") {
            if (!spec.plausibility_only || spec.calibration_only) {
                out_error = "case '" + spec.id + "' has inconsistent jedec_plausibility flags";
                return false;
            }
        } else {
            out_error = "case '" + spec.id + "' has unknown category '" + spec.category + "'";
            return false;
        }

        const JsonValue* ps = find_key(entry, "primary_source");
        if (!ps || ps->kind != JsonValue::Kind::Object) {
            out_error = "case '" + spec.id + "' missing primary_source object";
            return false;
        }
        if (!req_string(*ps, "authors", spec.provenance.authors, out_error) ||
            !req_int(*ps, "year", kMinYear, kMaxYear, spec.provenance.year, out_error) ||
            !req_string(*ps, "title", spec.provenance.title, out_error) ||
            !req_string(*ps, "publication", spec.provenance.publication, out_error) ||
            !req_string(*ps, "url_or_doc_id", spec.provenance.url_or_doc_id, out_error) ||
            !req_string(*ps, "pages", spec.provenance.pages, out_error) ||
            !req_string(*ps, "tables_and_figures", spec.provenance.tables_and_figures, out_error) ||
            !req_string_array(entry, "fitted_parameters", spec.provenance.fitted_parameters, out_error) ||
            !req_string_array(entry, "assumptions", spec.provenance.assumptions, out_error)) {
            return false;
        }
        if (!spec.provenance.complete(out_error)) {
            out_error = "case '" + spec.id + "': " + out_error;
            return false;
        }
        if (spec.calibration_only && spec.provenance.fitted_parameters.empty()) {
            out_error = "calibration_only case '" + spec.id + "' must list fitted_parameters";
            return false;
        }
        if (!is_safe_relative_path(board_file)) {
            out_error = "unsafe board_file path for case '" + spec.id + "'";
            return false;
        }

        std::string board_text;
        if (!read_file_text(base / board_file, board_text, out_error)) return false;
        JsonValue board_json;
        StrictJsonParser board_parser(board_text);
        if (!board_parser.parse(board_json, out_error)) {
            out_error = "invalid board fixture '" + board_file + "': " + out_error;
            return false;
        }
        if (!parse_board_fixture(board_json, spec, out_error)) {
            out_error = "board fixture '" + board_file + "': " + out_error;
            return false;
        }
        out_cases.push_back(std::move(spec));
    }
    return true;
}

ThermalValidationCaseResult run_thermal_validation_case(const ThermalValidationCaseSpec& spec) {
    ThermalValidationCaseResult res;
    res.id = spec.id;
    res.title = spec.title;
    res.category = spec.category;
    res.calibration_only = spec.calibration_only;
    res.plausibility_only = spec.plausibility_only;

    if (!spec.options.surface_loss.has_value()) {
        res.failed = true;
        res.termination_reason = "failed: natural convection and radiation option disabled";
        return res;
    }

    const StillAirScopeCheck scope = check_still_air_model_scope(spec.board, spec.options);
    res.still_air_in_scope = scope.in_scope;
    res.still_air_exclusions = scope.exclusions;

    // Validation suite runs keep tracking historical regression drift on excluded fixtures.
    ThermalDcOptions run_opt = spec.options;
    run_opt.allow_out_of_scope_still_air = true;
    const ThermalSolveResult sol = solve_thermal_steady(spec.board, run_opt);
    res.cell_size_um = sol.assumptions.cell_size_um;
    res.nx = sol.assumptions.nx;
    res.ny = sol.assumptions.ny;
    res.num_layers = sol.assumptions.num_layers;
    res.pcg_iters = sol.pcg_iters;
    res.pcg_rel_residual = sol.pcg_rel_residual;
    res.energy_balance_rel_err = sol.energy_balance_rel_err;
    if (sol.assumptions.surface_loss) {
        res.surface_rounds = sol.assumptions.surface_loss->rounds;
        res.surface_residual_c = sol.assumptions.surface_loss->residual_c;
    }

    if (!sol.ok) {
        if (sol.error.find("64 rounds") != std::string::npos) {
            res.oscillating = true;
            res.termination_reason = "oscillating: " + sol.error;
        } else {
            res.failed = true;
            res.termination_reason = "failed: " + sol.error;
        }
        return res;
    }
    if (!sol.assumptions.surface_loss || res.surface_rounds <= 0 ||
        !std::isfinite(res.surface_residual_c) || res.surface_residual_c > kMaxSurfaceResidualC) {
        res.oscillating = true;
        res.termination_reason = "oscillating: surface film residual exceeded tolerance";
        return res;
    }
    if (!std::isfinite(sol.energy_balance_rel_err) ||
        sol.energy_balance_rel_err > kMaxEnergyBalanceRelErr) {
        res.failed = true;
        res.termination_reason = "failed: energy balance relative error exceeded 1e-4";
        return res;
    }

    std::map<std::string, std::size_t> source_by_ref;
    for (std::size_t i = 0; i < spec.board.heat_sources.size(); ++i) {
        source_by_ref[spec.board.heat_sources[i].ref] = i;
    }

    const double t_amb = spec.board.materials.ambient_c;
    double sum_abs = 0.0;
    double sum_sq = 0.0;
    double sum_signed = 0.0;

    for (const auto& probe : spec.probes) {
        const auto it = source_by_ref.find(probe.ref);
        if (it == source_by_ref.end() || it->second >= sol.packages.size() ||
            !sol.packages[it->second].junction_rise_c.has_value()) {
            res.failed = true;
            res.termination_reason = "failed: missing package junction node for probe " + probe.ref;
            return res;
        }
        const double pred_rise = *sol.packages[it->second].junction_rise_c;
        const double pred_c = t_amb + pred_rise;
        const double signed_err = pred_c - probe.measured_c;

        ThermalValidationProbeResult pr;
        pr.ref = probe.ref;
        pr.quantity = probe.quantity;
        pr.measured_c = probe.measured_c;
        pr.predicted_c = pred_c;
        pr.signed_error_c = signed_err;
        pr.uncertainty_c = probe.uncertainty_c;
        pr.measured_rise_k = probe.measured_c - t_amb;
        pr.predicted_rise_k = pred_rise;

        const double abs_e = std::abs(signed_err);
        if (res.probes.empty() || abs_e > res.worst_abs_error_c) {
            res.worst_abs_error_c = abs_e;
            res.worst_signed_error_c = signed_err;
            res.worst_probe_ref = pr.ref;
        }
        sum_abs += abs_e;
        sum_sq += signed_err * signed_err;
        sum_signed += signed_err;
        res.probes.push_back(std::move(pr));
    }

    if (!res.probes.empty()) {
        const double inv = 1.0 / static_cast<double>(res.probes.size());
        res.mae_c = sum_abs * inv;
        res.rmse_c = std::sqrt(sum_sq * inv);
        res.mean_signed_error_c = sum_signed * inv;
    }
    res.converged = true;
    res.termination_reason = "converged";
    return res;
}

ThermalValidationSuiteResult summarize_thermal_validation_results(
    std::vector<ThermalValidationCaseResult> results) {
    ThermalValidationSuiteResult suite;
    suite.forced_air_note = "This comparison excludes the forced-air measurements at 1, 2 and 4 m/s.";
    suite.cases = std::move(results);
    for (const auto& c : suite.cases) {
        if (c.calibration_only) suite.calibration_holdout_ids.push_back(c.id);
    }
    accumulate_aggregate(suite.cases, false, suite.measured_validation);
    accumulate_aggregate(suite.cases, true, suite.jedec_plausibility);
    return suite;
}

ThermalValidationSuiteResult run_thermal_validation_suite(
    const std::vector<ThermalValidationCaseSpec>& specs) {
    std::vector<ThermalValidationCaseResult> results;
    results.reserve(specs.size());
    for (const auto& spec : specs) {
        results.push_back(run_thermal_validation_case(spec));
    }
    return summarize_thermal_validation_results(std::move(results));
}

bool check_thermal_validation_regression(
    const ThermalValidationSuiteResult& current,
    const std::string& baseline_json_path,
    double max_drift_k,
    std::string& out_diff) {
    out_diff.clear();
    if (!std::isfinite(max_drift_k) || max_drift_k < 0.0) {
        out_diff = "max_drift_k must be finite and non-negative";
        return false;
    }

    std::string text;
    if (!read_file_text(baseline_json_path, text, out_diff)) return false;

    JsonValue root;
    StrictJsonParser parser(text);
    if (!parser.parse(root, out_diff)) {
        out_diff = "invalid baseline JSON: " + out_diff;
        return false;
    }
    const JsonValue* base_cases = find_key(root, "cases");
    if (!base_cases || base_cases->kind != JsonValue::Kind::Array) {
        out_diff = "baseline JSON missing 'cases' array";
        return false;
    }

    std::map<std::string, std::map<std::string, double>> base_errors;
    for (const auto& bc : base_cases->arr_val) {
        std::string cid;
        if (!req_string(bc, "id", cid, out_diff)) return false;
        const JsonValue* probes = find_key(bc, "probes");
        if (!probes || probes->kind != JsonValue::Kind::Array) {
            out_diff = "baseline case '" + cid + "' missing probes array";
            return false;
        }
        const auto [entry, inserted] = base_errors.try_emplace(cid);
        if (!inserted) {
            out_diff = "duplicate baseline case " + cid;
            return false;
        }
        for (const auto& bp : probes->arr_val) {
            std::string ref;
            double se = 0.0;
            if (!req_string(bp, "ref", ref, out_diff) ||
                !req_number(bp, "signed_error_c", se, out_diff)) {
                return false;
            }
            if (!entry->second.emplace(ref, se).second) {
                out_diff = "duplicate baseline probe " + cid + ":" + ref;
                return false;
            }
        }
    }

    std::ostringstream diffs;
    diffs.imbue(std::locale::classic());
    diffs << std::fixed << std::setprecision(4);
    if (current.cases.empty()) {
        out_diff = "current suite contains no cases";
        return false;
    }
    std::map<std::string, std::set<std::string>> current_ids;
    for (const auto& c : current.cases) {
        const auto [entry, inserted] = current_ids.try_emplace(c.id);
        if (!inserted) {
            out_diff = "duplicate current case " + c.id;
            return false;
        }
        for (const auto& p : c.probes) {
            if (!entry->second.insert(p.ref).second) {
                out_diff = "duplicate current probe " + c.id + ":" + p.ref;
                return false;
            }
        }
        if (!c.converged || c.failed || c.oscillating) {
            diffs << "case " << c.id << " did not converge (" << c.termination_reason << ")\n";
            continue;
        }
        const auto cit = base_errors.find(c.id);
        if (cit == base_errors.end()) {
            diffs << "case " << c.id << " missing from baseline\n";
            continue;
        }
        for (const auto& p : c.probes) {
            const auto pit = cit->second.find(p.ref);
            if (pit == cit->second.end()) {
                diffs << "probe " << c.id << ":" << p.ref << " missing from baseline\n";
                continue;
            }
            const double drift = std::abs(p.signed_error_c - pit->second);
            if (drift > max_drift_k) {
                diffs << "probe " << c.id << ":" << p.ref << " drifted by " << drift
                      << " K (current=" << p.signed_error_c
                      << " K, baseline=" << pit->second
                      << " K, limit=" << max_drift_k << " K)\n";
            }
        }
    }
    for (const auto& [id, probes] : base_errors) {
        const auto found = current_ids.find(id);
        if (found == current_ids.end()) {
            diffs << "case " << id << " missing from current suite\n";
            continue;
        }
        for (const auto& [ref, error] : probes) {
            if (!found->second.contains(ref)) {
                diffs << "probe " << id << ":" << ref << " missing from current suite\n";
            }
        }
    }
    out_diff = diffs.str();
    return out_diff.empty();
}

std::string ThermalValidationSuiteResult::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"notice\": " << json_escape(notice) << ",\n";
    o << "  \"forced_air_note\": " << json_escape(forced_air_note) << ",\n";
    o << "  \"calibration_holdout_ids\": [";
    for (std::size_t i = 0; i < calibration_holdout_ids.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(calibration_holdout_ids[i]);
    }
    o << "],\n";
    o << "  \"measured_validation\": ";
    write_aggregate_json(o, measured_validation);
    o << ",\n";
    o << "  \"jedec_plausibility\": ";
    write_aggregate_json(o, jedec_plausibility);
    o << ",\n";
    o << "  \"cases\": [\n";
    for (std::size_t ci = 0; ci < cases.size(); ++ci) {
        const auto& c = cases[ci];
        o << "    {\n";
        o << "      \"id\": " << json_escape(c.id) << ",\n";
        o << "      \"title\": " << json_escape(c.title) << ",\n";
        o << "      \"category\": " << json_escape(c.category) << ",\n";
        o << "      \"calibration_only\": " << (c.calibration_only ? "true" : "false") << ",\n";
        o << "      \"plausibility_only\": " << (c.plausibility_only ? "true" : "false") << ",\n";
        o << "      \"converged\": " << (c.converged ? "true" : "false") << ",\n";
        o << "      \"failed\": " << (c.failed ? "true" : "false") << ",\n";
        o << "      \"oscillating\": " << (c.oscillating ? "true" : "false") << ",\n";
        o << "      \"termination_reason\": " << json_escape(c.termination_reason) << ",\n";
        o << "      \"still_air_in_scope\": " << (c.still_air_in_scope ? "true" : "false") << ",\n";
        o << "      \"still_air_exclusions\": [";
        for (std::size_t ei = 0; ei < c.still_air_exclusions.size(); ++ei) {
            if (ei > 0) o << ", ";
            const auto& ex = c.still_air_exclusions[ei];
            o << "{\"code\": " << json_escape(ex.code)
              << ", \"ref\": " << json_escape(ex.ref)
              << ", \"reason\": " << json_escape(ex.reason) << "}";
        }
        o << "],\n";
        o << "      \"cell_size_um\": " << json_num(c.cell_size_um, 2) << ",\n";
        o << "      \"nx\": " << c.nx << ",\n";
        o << "      \"ny\": " << c.ny << ",\n";
        o << "      \"num_layers\": " << c.num_layers << ",\n";
        o << "      \"surface_rounds\": " << c.surface_rounds << ",\n";
        o << "      \"surface_residual_c\": " << json_num(c.surface_residual_c, 9) << ",\n";
        o << "      \"pcg_iters\": " << c.pcg_iters << ",\n";
        o << "      \"pcg_rel_residual\": " << json_num(c.pcg_rel_residual, 12) << ",\n";
        o << "      \"energy_balance_rel_err\": " << json_num(c.energy_balance_rel_err, 12) << ",\n";
        o << "      \"worst_probe_ref\": " << (c.worst_probe_ref.empty() ? "null" : json_escape(c.worst_probe_ref)) << ",\n";
        o << "      \"worst_abs_error_c\": " << json_num(c.worst_abs_error_c, 4) << ",\n";
        o << "      \"worst_signed_error_c\": " << json_num(c.worst_signed_error_c, 4) << ",\n";
        o << "      \"mae_c\": " << json_num(c.mae_c, 4) << ",\n";
        o << "      \"rmse_c\": " << json_num(c.rmse_c, 4) << ",\n";
        o << "      \"mean_signed_error_c\": " << json_num(c.mean_signed_error_c, 4) << ",\n";
        o << "      \"probes\": [\n";
        for (std::size_t pi = 0; pi < c.probes.size(); ++pi) {
            const auto& p = c.probes[pi];
            o << "        {\"ref\": " << json_escape(p.ref)
              << ", \"quantity\": " << json_escape(p.quantity)
              << ", \"measured_c\": " << json_num(p.measured_c, 4)
              << ", \"predicted_c\": " << json_num(p.predicted_c, 4)
              << ", \"signed_error_c\": " << json_num(p.signed_error_c, 4)
              << ", \"uncertainty_c\": " << json_num(p.uncertainty_c, 4)
              << ", \"measured_rise_k\": " << json_num(p.measured_rise_k, 4)
              << ", \"predicted_rise_k\": " << json_num(p.predicted_rise_k, 4)
              << "}" << (pi + 1 < c.probes.size() ? ",\n" : "\n");
        }
        o << "      ]\n";
        o << "    }" << (ci + 1 < cases.size() ? ",\n" : "\n");
    }
    o << "  ]\n";
    o << "}\n";
    return o.str();
}

std::string ThermalValidationSummary::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"notice\": " << json_escape(notice)
      << ", \"calibration_holdout_excluded\": [";
    for (std::size_t i = 0; i < calibration_holdout_excluded.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(calibration_holdout_excluded[i]);
    }
    o << "], \"measured_boards\": [";
    for (std::size_t i = 0; i < measured_boards.size(); ++i) {
        const auto& b = measured_boards[i];
        if (i > 0) o << ", ";
        o << "{\"id\": " << json_escape(b.id)
          << ", \"source\": " << json_escape(b.source)
          << ", \"probe_count\": " << b.probe_count
          << ", \"mean_signed_error_c\": " << json_num(b.mean_signed_error_c, 4)
          << ", \"mae_c\": " << json_num(b.mae_c, 4)
          << ", \"rmse_c\": " << json_num(b.rmse_c, 4)
          << ", \"worst_signed_error_c\": " << json_num(b.worst_signed_error_c, 4)
          << ", \"worst_probe\": " << json_escape(b.worst_probe) << "}";
    }
    o << "], \"jedec_plausibility_note\": " << json_escape(jedec_plausibility_note)
      << ", \"jedec_plausibility_boards\": [";
    for (std::size_t i = 0; i < jedec_plausibility_boards.size(); ++i) {
        const auto& b = jedec_plausibility_boards[i];
        if (i > 0) o << ", ";
        o << "{\"id\": " << json_escape(b.id)
          << ", \"source\": " << json_escape(b.source)
          << ", \"signed_error_c\": " << json_num(b.signed_error_c, 4) << "}";
    }
    o << "], \"forced_air_note\": " << json_escape(forced_air_note) << "}";
    return o.str();
}

ThermalValidationSummary recorded_thermal_validation_summary() {
    ThermalValidationSummary s;
    s.calibration_holdout_excluded = {"eveloy_semi_g42_88_pqfp160_cal"};
    s.jedec_plausibility_note =
        "Six JEDEC JESD51-7 package-board comparisons against TI datasheet theta_JA values are "
        "plausibility checks only (not hardware measurements).";
    s.forced_air_note = "This comparison excludes the forced-air measurements at 1, 2 and 4 m/s.";
    // These values match the four decimal places in
    // bench/sweeps/2026-12-20_item155-thermal-validation/results.json.
    s.measured_boards = {
        {"eveloy_so8_jesd51_3_1s0p", "Eveloy (2003) Table 3.19, p. 86", 1, -17.7222, 17.7222, 17.7222, -17.7222, "U1"},
        {"eveloy_so8_jesd51_7_2s2p", "Eveloy (2003) Table 3.19, p. 86", 1, -10.6582, 10.6582, 10.6582, -10.6582, "U1"},
        {"eveloy_stage1_pqfp160_h", "Eveloy (2003) Table 3.2, p. 46", 1, 6.3455, 6.3455, 6.3455, 6.3455, "H"},
        {"eveloy_stage3_15pqfp_array", "Eveloy (2003) Table 3.4, p. 47", 15, 5.9281, 6.6753, 8.7134, 16.6314, "M"},
    };
    s.jedec_plausibility_boards = {
        {"jedec_jesd51_7_drv8833_pwp16", "TI DRV8833 SLVSAR1E Table 6.4, p. 5", -5.1343},
        {"jedec_jesd51_7_drv8833_rty16", "TI DRV8833 SLVSAR1E Table 6.4, p. 5", -0.1307},
        {"jedec_jesd51_7_drv8833_pw16", "TI DRV8833 SLVSAR1E Table 6.4, p. 5", -23.7841},
        {"jedec_jesd51_7_tps5430_dda8", "TI TPS5430 SLVS632L Sec. 5.4, pp. 4-5", -5.6906},
        {"jedec_jesd51_7_opa170_d8", "TI OPA170 SBOS557E Sec. 7.4, p. 8", -26.0282},
        {"jedec_jesd51_7_opa170_dbv5", "TI OPA170 SBOS557E Sec. 7.4, p. 8", -103.1069},
    };
    return s;
}

}  // namespace kr
