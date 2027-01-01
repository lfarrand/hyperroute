// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ai_subcircuit_synth.hpp"

#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/ai_datasheet_rag_bboxes.hpp"
#include "kr/portable_from_chars.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace kr::ai_subcircuit_synth {
namespace {
using namespace std;
namespace fs = std::filesystem;
using datasheet_rag::Chunk;

string path_text(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

Citation cite(const Chunk& row) {
    const auto& c = row.citation;
    return {
        path_text(c.pdf_path), static_cast<int>(c.page), {c.x0, c.y0, c.x1, c.y1}, c.excerpt, c.pdf_sha256};
}

[[noreturn]] void invalid(const Chunk& row, const string& reason) {
    const auto& c = row.citation;
    throw runtime_error(reason + " at " + path_text(c.pdf_path) + " p." + to_string(c.page) + " [" +
                        to_string(c.x0) + " " + to_string(c.y0) + " " + to_string(c.x1) + " " +
                        to_string(c.y1) + "] " + c.excerpt);
}

// Each scalar must occupy a complete row. Keep the source units in the
// citation. Only convert units if the dimension matches the requested field.
struct Cell {
    const Chunk& row;
    string value, unit;
    Spec read(const string& expected) const {
        double x{};
        const auto* end = value.data() + value.size();
        const auto parsed = from_chars_double(value.data(), end, x);
        if (parsed.ptr != end || parsed.ec != errc{} || !isfinite(x)) invalid(row, "Invalid number");
        if (unit == expected) return {x, cite(row)};
        if (expected == "V/s" && unit == "V/us") return {x * 1e6, cite(row)};
        if (expected == "fraction" && unit == "%") return {x / 100, cite(row)};
        if (expected == "fraction/dec" && unit == "%/dec") return {x / 100, cite(row)};
        if (expected == "Hz" || expected == "F" || expected == "H" || expected == "ohm" || expected == "S" ||
            expected == "A" || expected == "V" || expected == "W") {
            for (auto [prefix, scale] :
                 {pair{'p', 1e-12}, {'n', 1e-9}, {'u', 1e-6}, {'m', 1e-3}, {'k', 1e3}, {'M', 1e6}})
                if (unit == prefix + expected) return {x * scale, cite(row)};
        }
        invalid(row, "Expected " + expected);
    }
};

struct Table {
    map<string, Cell> cells;
    map<string, const Chunk*> duplicates;
    vector<Cited<Pin>> pins;

    void add(const string& key, const Chunk& row, const string& value, const string& unit = {}) {
        if (!cells.emplace(key, Cell{row, value, unit}).second) invalid(row, "Ambiguous " + key);
    }

    void load(const datasheet_rag::Index& index, const fs::path& source, bool passive) {
        enum class Section { Other, Absolute, Operating };
        Section section = Section::Other;
        size_t page = 0;
        for (const auto& row : index.chunks) {
            const auto& a = row.citation;
            if (a.pdf_path != source) continue;
            if (page != a.page) section = Section::Other;
            page = a.page;
            if (a.excerpt == "Absolute Maximum Ratings") section = Section::Absolute;
            if (a.excerpt == "Recommended Operating Conditions" || a.excerpt == "Electrical Characteristics")
                section = Section::Operating;
            if (a.excerpt == "Thermal Characteristics" || a.excerpt == "Pin Configuration")
                section = Section::Other;
            istringstream line(a.excerpt);
            line.imbue(locale::classic());
            string key, value, unit, extra;
            if (!(line >> key >> value)) continue;
            if (key.ends_with(':')) key.pop_back();
            line >> unit;
            const bool family = key.starts_with("R.") || key.starts_with("L.") || key.starts_with("D.") ||
                                key.starts_with("Cout.") || key.starts_with("ceramic.");
            if (family != passive) continue;
            if (section != Section::Other && (key == "Parameter" || key == "Symbol")) {
                const string columns = a.excerpt.substr(key.size());
                if (section == Section::Operating ? columns != " Min Typ Max Unit"
                                                  : columns != " Min Max Unit" && columns != " Max Unit")
                    invalid(row, "Check the table column order");
                continue;
            }
            if (!passive && row.kind == datasheet_rag::Kind::Pin) {
                pins.push_back({Pin{row.pin_number, row.name}, cite(row)});
                continue;
            }
            if (key == "Pin" && value != "Configuration" && value != "Name") {
                if (unit.empty() || (line >> extra)) invalid(row, "Expected Pin number role");
                pins.push_back({Pin{value, unit}, cite(row)});
                continue;
            }
            // Min / Typ / Max / Unit. Do not substitute a limit for a missing typical value.
            if (section == Section::Operating &&
                (key == "VIN" || key == "IOUT" || key == "VFB" || key == "FSW")) {
                string high, dimension;
                if (!(line >> high >> dimension) || (line >> extra)) invalid(row, "Check operating columns");
                if (key == "VIN") {
                    add("V_IN_min", row, value, dimension);
                    add("V_IN_max", row, high, dimension);
                } else if (key == "IOUT")
                    add("I_OUT_max", row, high, dimension);
                else
                    add(key == "VFB" ? "V_FB" : "f_SW", row, unit, dimension);
                continue;
            }
            if (section == Section::Absolute &&
                (key == "VIN" || key == "VOUT" || key == "IOUT" || key == "TJ")) {
                if (line >> extra) {
                    value = unit;
                    unit = extra;
                }
                key = key == "VIN"    ? "V_IN_abs_max"
                      : key == "VOUT" ? "V_OUT_abs_max"
                      : key == "IOUT" ? "I_OUT_abs_max"
                                      : "T_j_max";
            }
            // A feedback pin rating is not the feedback reference voltage.
            if (section == Section::Absolute && !key.ends_with("_abs_max") && key != "T_j_max") continue;
            if (key == "VFB") key = "V_FB";
            if (key == "FSW") key = "f_SW";
            if (line >> extra) unit = "ambiguous columns";
            // Repeated prose is irrelevant. Detect duplicate fields when they are read.
            if (cells.contains(key))
                duplicates.emplace(key, &row);
            else
                add(key, row, value, unit);
        }
    }

    const Cell* find(const string& key) const {
        if (auto it = duplicates.find(key); it != duplicates.end()) invalid(*it->second, "Duplicate " + key);
        const auto it = cells.find(key);
        return it == cells.end() ? nullptr : &it->second;
    }

    Spec number(const string& key, const string& unit) const {
        const Cell* cell = find(key);
        return cell ? cell->read(unit) : Spec{};
    }

    Cited<string> text(const string& key) const {
        const Cell* cell = find(key);
        if (!cell) return {};
        const auto& c = *cell;
        if (!c.unit.empty() || c.value.size() > 128 ||
            c.value.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-+.:") != string::npos)
            invalid(c.row, "Expected one identifier for " + key);
        return {c.value, cite(c.row)};
    }

    template <class T>
    Cited<T> choice(const string& key, initializer_list<pair<string_view, T>> values) const {
        const auto field = text(key);
        if (!field.value) return {};
        for (auto [name, item] : values)
            if (name == *field.value) return {item, field.source};
        invalid(cells.at(key).row, "Unsupported " + key);
    }

    Family family(const string& prefix, const string& unit) const {
        return {text(prefix + "footprint"), number(prefix + "voltage", "V"), number(prefix + "minimum", unit),
                number(prefix + "maximum", unit)};
    }

    Capacitor capacitor(const string& p) const {
        Capacitor c;
        c.family = family(p, "F");
        c.kind = choice<Dielectric>(p + "kind", {{"ClassII", Dielectric::ClassII},
                                                 {"Stable", Dielectric::Stable},
                                                 {"Aluminium", Dielectric::Aluminium}});
        c.esr_ohm = number(p + "ESR", "ohm");
        c.temperature_loss = number(p + "temperature_loss", "fraction");
        c.ripple_rms_a = number(p + "ripple_rms", "A");
        c.bias_loss = number(p + "bias_loss", "fraction");
        c.loss_per_decade = number(p + "aging", "fraction/dec");
        c.test_v_rms = number(p + "test_rms", "V");
        c.end_loss = number(p + "end_loss", "fraction");
        c.esr_multiplier = number(p + "esr_multiplier", "x");
        c.life_years = number(p + "seal_life", "yr");
        c.rated_hours = number(p + "rated_hours", "h");
        c.rated_c = number(p + "rated_temperature", "C");
        c.thermal_k_per_w = number(p + "thermal", "K/W");
        c.heating_interval_c = number(p + "heating_interval", "C");
        return c;
    }
};

Datasheet extract_sheet(const datasheet_rag::Index& index, const vector<fs::path>& files) {
    Table t;
    t.load(index, files.front(), false);
    t.load(index, files.back(), true);
    Datasheet d;
    d.topology = t.choice<Topology>("Topology", {{"SynchronousBuck", Topology::SynchronousBuck},
                                                 {"Buck", Topology::Buck},
                                                 {"LDO", Topology::Ldo},
                                                 {"SallenKeyLowPass", Topology::SallenKeyLowPass}});
    d.part = t.text("MPN");
    d.footprint = t.text("Footprint");
    d.pinout = std::move(t.pins);
    d.vin_min = t.number("V_IN_min", "V");
    d.vin_max = t.number("V_IN_max", "V");
    d.vin_abs_max = t.number("V_IN_abs_max", "V");
    d.vout_abs_max = t.number("V_OUT_abs_max", "V");
    d.iout_max = t.number("I_OUT_max", "A");
    d.iout_abs_max = t.number("I_OUT_abs_max", "A");
    d.v_fb = t.number("V_FB", "V");
    d.f_sw = t.number("f_SW", "Hz");
    d.dropout_v = t.number("Dropout", "V");
    d.gbw_hz = t.number("GBW", "Hz");
    d.slew_v_per_s = t.number("Slew", "V/s");
    d.theta_ja = t.number("theta_JA", "C/W");
    d.tj_max = t.number("T_j_max", "C");
    d.buck_loss_w = t.number("Buck_loss", "W");
    d.error_gm_s = t.number("Error_gm", "S");
    d.power_gm_s = t.number("Power_gm", "S");
    d.current_pole_hz = t.number("Current_pole", "Hz");
    d.internal_compensation = t.choice<bool>("Compensation", {{"internal", true}, {"external", false}});
    d.rc_ohm = t.number("Rc", "ohm");
    d.cc_f = t.number("Cc", "F");
    d.chf_f = t.number("Chf", "F");
    d.esr_min = t.number("ESR_min", "ohm");
    d.esr_max = t.number("ESR_max", "ohm");
    d.resistor = t.family("R.", "ohm");
    d.resistor_w = t.number("R.power", "W");
    d.inductor = t.family("L.", "H");
    d.isat_a = t.number("L.Isat", "A");
    d.irms_a = t.number("L.Irms", "A");
    d.diode_part = t.text("D.part");
    d.diode_footprint = t.text("D.footprint");
    d.diode_reverse_v = t.number("D.reverse", "V");
    d.diode_forward_a = t.number("D.forward", "A");
    d.diode_drop_v = t.number("D.drop", "V");
    d.ceramic = t.capacitor("ceramic.");
    d.output = t.capacitor("Cout.");
    return d;
}

string uri(const string& path) {
    string encoded = "file://";
    constexpr char digits[] = "0123456789ABCDEF";
    for (unsigned char c : path) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '/' ||
            c == '.' || c == '-' || c == '_')
            encoded += static_cast<char>(c);
        else {
            encoded += '%';
            encoded += digits[c >> 4];
            encoded += digits[c & 15];
        }
    }
    return encoded;
}

string escape(const string& text) {
    string result;
    for (char c : text) {
        if (c == '&')
            result += "&amp;";
        else if (c == '<')
            result += "&lt;";
        else if (c == '>')
            result += "&gt;";
        else
            result += c;
    }
    return result;
}

void reports(Result& result, const datasheet_rag::Index& index, unsigned years) {
    ostringstream csv, html;
    csv.imbue(locale::classic());
    html.imbue(locale::classic());
    csv << "Ref,dx_mm,dy_mm,rotation_deg\n";
    for (const auto& p : result.cluster)
        csv << p.refdes << ',' << p.dx_mm << ',' << p.dy_mm << ',' << p.rot_deg << '\n';
    html << "<!doctype html><meta charset=utf-8><title>Verified parts</title>"
         << "<style>body{font:16px/1.5 system-ui;color:#142836;margin:3%}"
            "table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}"
            "td,th{padding:.5em;border:1px solid #ced8dc;text-align:left;vertical-align:top}"
            "th{color:white;background:#204655}a{color:#075d8b}summary{cursor:pointer}</style>"
         << "<h1>Verified parts</h1><h2>Measured response</h2>"
         << "<table border=1><tr><th>Corner<th>Effective C (F)<th>ESR (ohm)<th>Ripple (mV)"
            "<th>Droop (mV)<th>Phase margin (deg)<th>Gain margin (dB)<th>Cutoff (Hz)</tr>\n";
    for (size_t i = result.history.size() - 2; i < result.history.size(); ++i) {
        const auto& run = result.history[i];
        const auto& m = *run.simulation.measured;
        html << "<tr><td>" << (run.corner == Corner::Day1 ? "Day 1" : "Year " + to_string(years)) << "<td>"
             << run.effective_f << "<td>" << run.esr_ohm << "<td>" << m.ripple_mv << "<td>" << m.droop_mv
             << "<td>" << m.phase_margin_deg << "<td>" << (m.gain_margin_lower_bound ? "&gt;= " : "")
             << m.gain_margin_db << "<td>";
        if (m.cutoff_hz > 0) html << m.cutoff_hz;
        html << "</tr>\n";
    }
    html << "</table><h2>Parts</h2><p>Margins show the remaining rating in percent.</p>"
         << "<table border=1><tr><th>Part<th>Value<th>Footprint<th>Rating (V)<th>Day 1 (%)<th>Year " << years
         << " (%)<th>PDF evidence (points)</tr>\n";
    for (const auto& part : result.bom) {
        html << "<tr><td>" << part.refdes << "<td>" << escape(part.value) << "<td>" << escape(part.package)
             << "<td>" << part.voltage_rating << "<td>" << 100 * part.corner_margin[0] << "<td>"
             << 100 * part.corner_margin[1] << "<td><details><summary>" << part.pdf_citations.size()
             << " cited rows</summary>";
        for (const auto& c : part.pdf_citations) {
            const auto row = ranges::find_if(index.chunks, [&](const Chunk& r) { return cite(r) == c; });
            if (row == index.chunks.end()) throw runtime_error("Cannot locate the cited row");
            const auto& box = row->media_box;
            const auto [x, y, right, top] = c.bbox_pt;
            html << setprecision(17) << "<a href=\"" << uri(c.pdf_path) << "#page=" << c.page_number
                 << "&amp;viewrect=" << x - box[0] << ',' << box[3] - top << ',' << right - x << ','
                 << top - y << "\" title=\"SHA-256 " << c.sha256 << "\">" << setprecision(8)
                 << escape(c.pdf_path.substr(c.pdf_path.find_last_of('/') + 1)) << " p." << c.page_number
                 << " [" << x << ", " << y << ", " << right << ", " << top << "] " << escape(c.excerpt)
                 << "</a><br>\n";
        }
        html << "</details></tr>\n";
    }
    result.bom_html = html.str() + "</table>\n";
    result.placement_csv = csv.str();
}

void publish(const fs::path& dir, const Result& result) {
    if (!bom_datasheet::local_path(fs::absolute(dir).parent_path()) || !fs::create_directory(dir))
        throw runtime_error("Select a new local output directory");
    auto write = [&](const char* name, const string& bytes) {
        ofstream file(dir / name, ios::binary);
        file << bytes;
        file.close();
        if (!file) throw runtime_error(string("Cannot write ") + name);
    };
    try {
        write("bom.html", result.bom_html);
        write("placement_cluster.csv", result.placement_csv);
        write("subcircuit.kicad_sch", result.schematic);
    } catch (...) {
        error_code ec;
        for (auto file : {"subcircuit.kicad_sch", "placement_cluster.csv", "bom.html"})
            fs::remove(dir / file, ec);
        fs::remove(dir, ec);
        throw;
    }
}
} // namespace

Result synthesize_pdf(const PdfJob& job) {
    Result result;
    try {
        vector<fs::path> files{job.ic};
        if (!job.passives.empty()) files.push_back(job.passives);
        for (auto& path : files) {
            if (!bom_datasheet::local_path(path)) throw runtime_error("Select a local datasheet PDF");
            path = fs::absolute(path).lexically_normal();
        }
        const auto index = datasheet_rag::scan_selected(files);
        if (!index.diagnostics.empty()) {
            const auto& issue = index.diagnostics.front();
            throw runtime_error(path_text(issue.path) + " p." + to_string(issue.page) + " " + issue.code);
        }
        auto d = extract_sheet(index, files);
        result = synthesize(d, job.target, job.options);
        if (result.status == Status::Refused) {
            for (auto& reason : result.reasons)
                if (reason.starts_with("missing "))
                    reason += " (no cited row in " + path_text(files.front()) +
                              (files.size() == 2 ? " or " + path_text(files.back()) : "") + ")";
            return result;
        }
        reports(result, index, job.target.years);
        // Recheck both files after the last solver call, before publication.
        for (const auto& path : files) {
            const auto it =
                ranges::find_if(index.chunks, [&](const Chunk& r) { return r.citation.pdf_path == path; });
            if (it == index.chunks.end() ||
                !datasheet_rag::resolve(index, it->citation, 1024, 1024).error.empty())
                throw runtime_error("Read the changed PDF again: " + path_text(path));
        }
        if (!job.destination.empty()) publish(job.destination, result);
    } catch (const exception& e) {
        result = {};
        result.reasons.emplace_back(e.what());
    }
    return result;
}

decltype(ai::EngineeringHost::ngspice) bind_pdf_probe(size_t circuit, PdfJob job) {
    job.destination.clear();
    return [circuit, job = std::move(job)](Board,
                                           ai::NgspiceProbe request) -> optional<ai_reasoning::SpiceResult> {
        // Count one step per analysis. Each trial has two lifetime corners.
        const size_t steps = job.target.topology == Topology::SallenKeyLowPass ? 6 : 4;
        if (request.circuit != circuit || request.max_steps < steps * job.target.attempts) return {};
        const auto result = synthesize_pdf(job);
        if (result.status != Status::Verified) return {};
        ai_reasoning::SpiceResult response{steps * result.history.back().attempt, {}};
        for (size_t i = result.history.size() - 2; i < result.history.size(); ++i) {
            const auto& run = result.history[i];
            const auto& m = *run.simulation.measured;
            const string prefix = run.corner == Corner::Day1 ? "day1_" : "aged_";
            response.numbers[prefix + "phase_margin"] = {m.phase_margin_deg, "deg"};
            response.numbers[prefix + (m.gain_margin_lower_bound ? "gain_margin_bound" : "gain_margin")] = {
                m.gain_margin_db, "dB"};
            response.numbers[prefix + "ripple"] = {m.ripple_mv, "mV"};
            response.numbers[prefix + "droop"] = {m.droop_mv, "mV"};
            if (m.cutoff_hz > 0) response.numbers[prefix + "cutoff"] = {m.cutoff_hz, "Hz"};
        }
        return response;
    };
}
} // namespace kr::ai_subcircuit_synth
