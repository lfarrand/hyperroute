// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_regulatory_ota.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <locale>
#include <numbers>
#include <sstream>

namespace kr {
namespace {

using Input = RfRegulatoryOtaInput;
using Report = RfRegulatoryOtaReport;
using Profile = RfProfile;
using Number = std::optional<double>;
constexpr double field_offset = 95.23;  // dBm EIRP to dBuV/m at 3 m.
constexpr double pi = std::numbers::pi;

double db(double power) { return 10 * std::log10(power); }
bool valid(Number x) { return x && std::isfinite(*x); }
bool positive(Number x) { return valid(x) && *x > 0; }
bool nonnegative(Number x) { return valid(x) && *x >= 0; }
bool in(double x, double low, double high) { return x >= low && x <= high; }

void note(Report& r, const std::string& name, const std::string& status = "unassessed") {
    r.findings.push_back({name, status, {}, {}, {}});
}

void measure(Report& r, const std::string& name, Number value, Number limit = {}, bool minimum = false) {
    if (!valid(value)) {
        r.findings.push_back({name, "unassessed", {}, limit, {}});
    } else if (limit) {
        double margin = minimum ? *value - *limit : *limit - *value;
        // Subtracting MHz endpoints (e.g. 868.6 - 868.3) can move an
        // exactly fitting channel below zero by a fraction of a microhertz.
        if (std::abs(margin) < 1e-12) margin = 0;
        r.findings.push_back({name, margin < 0 ? "risk" : "within_mask", value, limit, margin});
    } else {
        r.findings.push_back({name, "estimate", value, {}, {}});
    }
}

Number eirp(Number power, Number loss, Number gain) {
    if (!valid(power) || !nonnegative(loss) || !valid(gain)) return {};
    return *power - *loss + *gain;
}

void dts_or_hopping(const Input& i, Report& r, Number radiated, bool low_band) {
    double cap = 30;
    if (i.profile == Profile::fcc_247_fhss) {
        if (!i.hopping_channels) return note(r, "hopping_channels");
        const unsigned n = *i.hopping_channels;
        if (low_band) {
            if (!positive(i.bandwidth_20db_mhz)) return note(r, "bandwidth_20db_mhz");
            measure(r, "bandwidth_20db_mhz", i.bandwidth_20db_mhz, 0.5);
            measure(r, "hopping_channels", n, *i.bandwidth_20db_mhz < 0.25 ? 50 : 25, true);
            if (n < 50) cap = db(250);
        } else {
            measure(r, "hopping_channels", n, 15, true);
            if (n < 75) cap = db(125);
        }
    } else {
        measure(r, "bandwidth_6db_mhz", i.bandwidth_6db_mhz, 0.5, true);
        measure(r, "conducted_dbm_3khz", i.conducted_dbm_3khz, 8);
    }
    if (i.profile == Profile::rss_247_dts) {
        measure(r, "conducted_dbm", i.conducted_dbm, 30);
        measure(r, "eirp_dbm", radiated, db(4000));
        return;
    }
    // Ordinary links under 15.247(b), excluding fixed point-to-point exceptions.
    measure(r, "eirp_dbm", radiated, cap + 6);
    if (!valid(i.peak_realized_gain_dbi)) return note(r, "gain_backoff_db");
    const double reduction = std::max(0., *i.peak_realized_gain_dbi - 6);
    measure(r, "gain_backoff_db", reduction);
    measure(r, "conducted_dbm", i.conducted_dbm, cap - reduction);
}

// RSS-247 issue 4, section 7.3. Indoor non-vehicle equipment only.
// B is occupied bandwidth in MHz. Require one sub-band per measurement.
void lan(const Input& i, Report& r, Number radiated) {
    if (!positive(i.occupied_mhz)) return note(r, "occupied_mhz");
    const double b = *i.occupied_mhz;
    const auto fits = [&](double lo, double hi) {
        return i.frequency_mhz - b / 2 >= lo && i.frequency_mhz + b / 2 <= hi;
    };
    if (fits(5150, 5250)) {
        measure(r, "eirp_dbm", radiated, std::min(db(200), 10 + db(b)));
        measure(r, "eirp_dbm_mhz", i.eirp_dbm_mhz, 10);
    } else if (fits(5250, 5350) || fits(5470, 5725)) {
        measure(r, "conducted_dbm", i.conducted_dbm, std::min(db(250), 11 + db(b)));
        measure(r, "conducted_dbm_mhz", i.conducted_dbm_mhz, 11);
        measure(r, "eirp_dbm", radiated, std::min(30., 17 + db(b)));
        r.lab_cases.emplace_back("Verify DFS, TPC and applicable elevation mask.");
    } else if (fits(5725, 5850)) {
        measure(r, "bandwidth_6db_mhz", i.bandwidth_6db_mhz, 0.5, true);
        if (!valid(i.peak_realized_gain_dbi)) return note(r, "gain_backoff_db");
        const double cap = 30 - std::max(0., *i.peak_realized_gain_dbi - 6);
        measure(r, "conducted_dbm", i.conducted_dbm, cap);
        measure(r, "conducted_dbm_500khz", i.conducted_dbm_500khz, cap);
        measure(r, "eirp_dbm", radiated, 36);
    } else if (fits(5850, 5895)) {
        const bool ap = i.profile == Profile::rss_247_indoor_ap;
        measure(r, "bandwidth_6db_mhz", i.bandwidth_6db_mhz, 0.5, true);
        measure(r, "eirp_dbm", radiated, ap ? 36 : 30);
        measure(r, "eirp_dbm_mhz", i.eirp_dbm_mhz, ap ? 20 : 14);
    } else {
        note(r, "unsupported_or_split_subband", "review");
    }
}

void short_range(const Input& i, Report& r, Number radiated) {
    // EN 300 220-2 V3.3.1, duty-cycle route (no polite access credit).
    struct Band { double low, high, mw, duty; };
    constexpr Band bands[] = {{862, 863, 25, 0.1}, {863, 865, 25, 0.1}, {865, 868, 25, 1},
                              {868, 868.6, 25, 1}, {868.7, 869.2, 25, 0.1},
                              {869.4, 869.65, 500, 10}, {869.7, 870, 25, 1}};
    for (auto band : bands) {
        if (!in(i.frequency_mhz, band.low, band.high)) continue;
        const bool low_power = band.low == 869.7 && radiated && *radiated - 2.15 <= db(5);
        measure(r, "erp_dbm", radiated ? Number(*radiated - 2.15) : Number{}, db(low_power ? 5 : band.mw));
        if (!low_power)
            measure(r, "duty_percent", nonnegative(i.duty_percent) ? i.duty_percent : Number{}, band.duty);
        const double room = 2 * std::min(i.frequency_mhz - band.low, band.high - i.frequency_mhz);
        measure(r, "occupied_mhz", positive(i.occupied_mhz) ? i.occupied_mhz : Number{},
                std::min(room, band.low == 862 ? 0.35 : band.high - band.low));
        return;
    }
    note(r, "outside_profile_band", "risk");
}

struct UwbMask { double mean, peak; };
UwbMask uwb_mask(Profile profile, double f) {
    if (profile == Profile::en_302_065_generic) {
        // EN 302 065-1 V2.1.1 tables 2 and 3, without mitigation.
        if (f <= 1600) return {-90, -50};
        if (f <= 2700) return {-85, -45};
        if (f <= 3400) return {-70, -36};
        if (f <= 3800) return {-80, -40};
        if (f <= 6000) return {-70, -30};
        if (f <= 8500) return {-41.3, 0};
        if (f <= 10600) return {-65, -25};
        return {-85, -45};
    }
    // 15.521(d) applies the tighter limit at a boundary.
    const bool indoor = profile == Profile::fcc_517_indoor;
    if (f <= 1610) return {-75.3, 0};
    if (f <= 1990) return {indoor ? -53.3 : -63.3, 0};
    if (f <= 3100 || f >= 10600) return {indoor ? -51.3 : -61.3, 0};
    return {-41.3, 0};
}

void uwb(const Input& i, Report& r) {
    const bool us = i.profile != Profile::en_302_065_generic;
    const double f = i.frequency_mhz;
    if (us) {
        if (!in(f, 3100, 10600)) return note(r, "outside_profile_band", "risk");
        measure(r, "uwb_bandwidth_mhz", positive(i.occupied_mhz) ? i.occupied_mhz : Number{},
                2 * std::min(f - 3100, 10600 - f));
    }
    const auto mask = uwb_mask(i.profile, f);
    measure(r, "eirp_dbm_mhz", i.eirp_dbm_mhz, mask.mean);
    measure(r, "peak_eirp_dbm_50mhz", i.peak_eirp_dbm_50mhz, mask.peak);
    bool lower = false, upper = false;
    unsigned index = 0;
    for (const auto& bin : i.uwb_spectrum) {
        const auto key = "uwb_" + std::to_string(++index) + "_";
        if (!positive(bin.mhz) || (us && bin.mhz <= 960)) {
            note(r, key + "unsupported_frequency");
            continue;
        }
        measure(r, key + "mhz", bin.mhz);
        measure(r, key + "eirp_dbm_mhz", bin.mean_eirp_dbm_mhz, uwb_mask(i.profile, bin.mhz).mean);
        if (us && (in(bin.mhz, 1164, 1240) || in(bin.mhz, 1559, 1610))) {
            measure(r, key + "gps_eirp_dbm", bin.gps_eirp_dbm, -85.3);
            if (bin.mhz <= 1240) lower = true;
            else upper = true;
        }
    }
    if (us && !lower) note(r, "gps_1164_1240_mhz");
    if (us && !upper) note(r, "gps_1559_1610_mhz");
}

void regional(const Input& i, Report& r) {
    const double f = i.frequency_mhz;
    if (!positive(f)) return note(r, "frequency_mhz");
    measure(r, "frequency_mhz", f);
    const auto p = i.profile;
    if (r.profile == "unspecified") return note(r, "profile");
    if (p == Profile::fcc_517_indoor || p == Profile::fcc_519_handheld || p == Profile::en_302_065_generic)
        return uwb(i, r);
    if (!valid(i.conducted_dbm)) note(r, "transmitter_conducted_dbm");
    if (!nonnegative(i.insertion_loss_db)) note(r, "insertion_loss_db");
    if (!valid(i.peak_realized_gain_dbi)) note(r, "peak_realized_gain_dbi");
    const auto radiated = eirp(i.conducted_dbm, i.insertion_loss_db, i.peak_realized_gain_dbi);
    if (p == Profile::rss_247_indoor_ap || p == Profile::rss_247_indoor_client)
        return lan(i, r, radiated);
    if (p == Profile::en_300_220_duty) return short_range(i, r, radiated);

    const bool european = p == Profile::en_300_328_non_hopping || p == Profile::en_300_328_fhss;
    const bool low = !european && in(f, 902, 928);
    if (!low && !in(f, 2400, 2483.5) && !(p == Profile::fcc_249 && in(f, 5725, 5875)))
        return note(r, "outside_profile_band", "risk");
    const double room = low ? std::min(f - 902, 928 - f) :
        f >= 5725 ? std::min(f - 5725, 5875 - f) : std::min(f - 2400, 2483.5 - f);
    measure(r, "occupied_mhz", positive(i.occupied_mhz) ? i.occupied_mhz : Number{}, 2 * room);
    if (european) {
        measure(r, "eirp_dbm", radiated, 20);
        if (p == Profile::en_300_328_non_hopping) measure(r, "eirp_dbm_mhz", i.eirp_dbm_mhz, 10);
    } else if (p == Profile::fcc_249) {
        measure(r, "eirp_dbm", radiated, 2 * db(50000) - field_offset);
    } else {
        dts_or_hopping(i, r, radiated, low);
    }
}

void grant_review(const Input& i, Report& r) {
    const auto& g = i.grant;
    bool missing = false, change = false, new_host = false;
    const auto compare = [&](const std::string& key, bool known, bool deviates, bool host = false) {
        if (!known) {
            missing = true;
            note(r, "grant_" + key);
        } else if (deviates) {
            if (host) new_host = true;
            else change = true;
            note(r, "grant_" + key, "review");
        }
    };
    compare("record", !g.dated_grant_id.empty(), false);
    const auto known_type = [](RfAntenna type) {
        return type >= RfAntenna::PCB_IFA && type <= RfAntenna::Patch;
    };
    compare("antenna_type", known_type(g.grant_antenna_type) && known_type(i.antenna_type),
            i.antenna_type != g.grant_antenna_type);
    compare("gain", valid(g.grant_max_gain_dbi) && valid(i.peak_realized_gain_dbi),
            i.peak_realized_gain_dbi > g.grant_max_gain_dbi);
    compare("separation", nonnegative(g.host_min_separation_mm) && nonnegative(i.separation_mm),
            i.separation_mm < g.host_min_separation_mm, true);
    compare("co_location", g.co_located_tx_allowed.has_value() && i.co_located_tx.has_value(),
            i.co_located_tx.value_or(false) && !g.co_located_tx_allowed.value_or(false), true);
    const auto layout = [&](const char* key, const std::string& spec, const std::string& actual) {
        if (g.grant_antenna_type == RfAntenna::PCB_IFA || !spec.empty())
            compare(key, !spec.empty() && !actual.empty(), spec != actual);
    };
    layout("dimensions", g.approved.dimensions, i.host.dimensions);
    layout("stackup", g.approved.stackup, i.host.stackup);
    layout("keepout", g.approved.keepout, i.host.keepout);
    layout("feed_trace", g.approved.feed_trace, i.host.feed_trace);
    layout("ground_plane", g.approved.ground_plane, i.host.ground_plane);

    // Conservative escalation paths for review with the grantee. Known
    // deviations remain visible even if other evidence is incomplete.
    if (g.dated_grant_id.empty()) return;
    if (new_host) r.grant_review = "NEW_EQUIPMENT_AUTHORIZATION_REQUIRED";
    else if (change) r.grant_review = "CLASS_II_PERMISSIVE_CHANGE_REQUIRED";
    else if (!missing && !i.dated_evidence_id.empty() && !i.operating_state.empty())
        r.grant_review = "PERMISSIVE_REUSE_ELIGIBLE";
}

// 15.205(a) above 960 MHz, including all harmonics of the supported carriers.
bool restricted(double lo, double hi) {
    constexpr double bands[][2] = {
        {960,1240}, {1300,1427}, {1435,1626.5}, {1645.5,1646.5}, {1660,1710},
        {1718.8,1722.2}, {2200,2300}, {2310,2390}, {2483.5,2500}, {2690,2900},
        {3260,3267}, {3332,3339}, {3345.8,3358}, {3600,4400}, {4500,5150},
        {5350,5460}, {7250,7750}, {8025,8500}, {9000,9200}, {9300,9500},
        {10600,12700}, {13250,13400}, {14470,14500}, {15350,16200}, {17700,21400},
        {22010,23120}, {23600,24000}, {31200,31800}, {36430,36500}
    };
    for (const auto& band : bands)
        if (lo <= band[1] && hi >= band[0]) return true;
    return hi > 38600;
}

void emission(Report& r, const std::string& key, double f, const RfEmission& bin, bool harmonic_249) {
    if (!positive(f) || !nonnegative(bin.span_mhz)) return note(r, key + "frequency_or_span");
    measure(r, key + "mhz", f);
    const double low = f - bin.span_mhz / 2;
    // Average-field screen only. Lower frequencies require a different detector.
    if (low <= 1000) return note(r, key + "detector");
    const bool overlap = restricted(low, f + bin.span_mhz / 2);
    note(r, key + "restricted_band", overlap ? "overlap" : "outside");
    const auto power = eirp(bin.conducted_dbm, bin.insertion_loss_db, bin.realized_gain_dbi);
    if (!valid(bin.conducted_dbm)) note(r, key + "conducted_dbm");
    if (!nonnegative(bin.insertion_loss_db)) note(r, key + "insertion_loss_db");
    if (!valid(bin.realized_gain_dbi)) note(r, key + "realized_gain_dbi");
    // 500 uV/m is 53.9794 dBuV/m (nominally 54), or about -41.2 dBm.
    const Number limit = overlap || harmonic_249 ? Number(2 * db(500)) : Number{};
    measure(r, key + "eirp_dbm", power, limit ? Number(*limit - field_offset) : Number{});
    measure(r, key + "field_dbuv_m_3m", power ? Number(*power + field_offset) : Number{}, limit);
    if (!limit) note(r, key + "out_of_band_attenuation");
}

// Integrate dual-polarisation cell powers over solid angle. Active EIS
// thresholds combine as reciprocal powers before taking the harmonic mean.
Number sphere(const RfSphere& grid, bool sensitivity = false) {
    const auto rows = grid.theta_count, cols = grid.phi_count;
    if (rows < 3 || cols < 4 || grid.cells.size() / cols != rows || grid.cells.size() % cols != 0)
        return {};
    double sum = 0;
    for (std::size_t j = 0; j < rows; ++j) {
        const double weight = (std::cos(pi * j / rows) - std::cos(pi * (j + 1) / rows)) / (2. * cols);
        for (std::size_t k = 0; k < cols; ++k) {
            for (double x : grid.cells[j * cols + k]) {
                if (!nonnegative(x) || (sensitivity && x == 0)) return {};
                sum += weight * (sensitivity ? 1 / x : x);
            }
        }
    }
    if (!positive(sum)) return {};
    return sensitivity ? 1 / sum : sum;
}

void ota(const Input& i, Report& r) {
    const auto& o = i.ota;
    Number efficiency = o.total_efficiency;
    if (!o.realized_gain.cells.empty()) efficiency = sphere(o.realized_gain);
    if (!positive(efficiency) || *efficiency > 1 + 1e-12) efficiency.reset();
    if (efficiency) *efficiency = std::min(*efficiency, 1.);
    measure(r, "total_efficiency", efficiency);
    Number loss;
    if (efficiency && nonnegative(i.insertion_loss_db)) loss = *i.insertion_loss_db - db(*efficiency);
    measure(r, "trp_dbm", loss && valid(i.conducted_dbm) ? Number(*i.conducted_dbm - *loss) : Number{});
    const auto chamber = sphere(o.measured_eirp_mw);
    measure(r, "measured_trp_dbm", chamber ? Number(db(*chamber)) : Number{});

    // Chamber thresholds already include installed losses and desense.
    if (o.active_rx_test_id.empty()) note(r, "active_rx_test_id");
    if (!valid(o.rx_sensitivity_dbm)) note(r, "rx_sensitivity_dbm");
    if (!nonnegative(o.desense_db)) note(r, "desense_db");
    const auto active = o.active_rx_test_id.empty() ? Number{} : sphere(o.active_eis_mw, true);
    measure(r, "measured_tis_dbm", active ? Number(db(*active)) : Number{});
    Number threshold;
    if (!o.active_rx_test_id.empty() && valid(o.rx_sensitivity_dbm) && nonnegative(o.desense_db))
        threshold = *o.rx_sensitivity_dbm + *o.desense_db;
    measure(r, "estimated_tis_dbm", threshold && loss ? Number(*threshold + *loss) : Number{});

    if (!threshold || !positive(i.frequency_mhz) || !nonnegative(i.insertion_loss_db) ||
        !valid(o.peer_eirp_dbm) || !valid(o.rx_directional_gain_dbi) || !positive(o.distance_m) ||
        *o.distance_m < 1 || !positive(o.path_exponent) || !nonnegative(o.extra_loss_db) ||
        !nonnegative(o.required_margin_db) || r.service == "unspecified")
        return note(r, "directional_link");
    // Friis at 1 m followed by log-distance attenuation. Directional
    // realized gain replaces the sphere average for this particular link.
    const double reference = 2 * db(4 * pi * i.frequency_mhz / 299.792458);
    const double budget = *o.peer_eirp_dbm + *o.rx_directional_gain_dbi - *i.insertion_loss_db -
                          o.extra_loss_db - *threshold - reference;
    measure(r, "fade_margin_db", budget - o.path_exponent * db(*o.distance_m), o.required_margin_db, true);
    const double range = std::pow(10., (budget - o.required_margin_db) / (10 * o.path_exponent));
    measure(r, "range_m", range >= 1 ? Number(range) : Number{});
}

}  // namespace

RfRegulatoryOtaReport RfRegulatoryOtaScreener::screen(const Input& i) {
    constexpr const char* profiles[] = {
        "unspecified", "FCC 15.247 DTS", "FCC 15.247 FHSS", "FCC 15.249", "FCC 15.517 indoor",
        "FCC 15.519 handheld", "ETSI EN 300 328 non-FHSS", "ETSI EN 300 328 FHSS",
        "ETSI EN 300 220-2 duty cycle", "ETSI EN 302 065-1 generic", "ISED RSS-247 DTS",
        "ISED RSS-247 indoor AP", "ISED RSS-247 indoor client"
    };
    constexpr const char* services[] = {"unspecified", "BLE", "Wi-Fi", "LoRa", "LTE-M", "NB-IoT", "GNSS"};
    Report r;
    const auto profile = static_cast<unsigned>(i.profile);
    const auto service = static_cast<unsigned>(i.ota.service);
    r.profile = profiles[profile < std::size(profiles) ? profile : 0];
    r.service = services[service < std::size(services) ? service : 0];
    r.dated_evidence_id = i.dated_evidence_id;
    r.operating_state = i.operating_state;
    r.dated_grant_id = i.grant.dated_grant_id;
    r.active_rx_test_id = i.ota.active_rx_test_id;
    r.lab_cases = {"Confirm equipment class, operating modes, antenna grant and exposure conditions.",
                   "Measure calibrated conducted spectrum, band edges and radiated spurs in each mode.",
                   "Measure dual-polarisation TRP over a full sphere.",
                   "Measure active receiver thresholds and TIS with simultaneous transmitters."};
    if (i.dated_evidence_id.empty()) note(r, "dated_evidence_id");
    if (i.operating_state.empty()) note(r, "operating_state");
    regional(i, r);
    const bool part_15_c = i.profile == Profile::fcc_247_dts || i.profile == Profile::fcc_247_fhss ||
                           i.profile == Profile::fcc_249;
    if (part_15_c || i.profile == Profile::fcc_517_indoor || i.profile == Profile::fcc_519_handheld)
        grant_review(i, r);
    if (part_15_c) {
        for (std::size_t n = 0; n < i.harmonics.size(); ++n)
            emission(r, "h" + std::to_string(n + 2) + "_", i.frequency_mhz * (n + 2), i.harmonics[n],
                     i.profile == Profile::fcc_249);
        if (i.band_edges.empty()) note(r, "band_edge_spectrum");
        unsigned index = 0;
        for (const auto& edge : i.band_edges)
            emission(r, "edge_" + std::to_string(++index) + "_", edge.mhz, edge.bin, false);
    }
    ota(i, r);
    return r;
}

namespace {

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string html(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else out += c;
    }
    return out;
}

std::string number(Number n) {
    if (!valid(n)) return "null";
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(12) << *n;
    return os.str();
}

}  // namespace

std::string RfRegulatoryOtaReport::to_json() const {
    std::ostringstream out;
    out << "{\"prescreen_only\":true,\"disclaimer\":" << quote(disclaimer)
        << ",\"profile\":" << quote(profile) << ",\"dated_evidence_id\":" << quote(dated_evidence_id)
        << ",\"operating_state\":" << quote(operating_state) << ",\"dated_grant_id\":" << quote(dated_grant_id)
        << ",\"grant_review\":" << quote(grant_review) << ",\"service\":" << quote(service)
        << ",\"active_rx_test_id\":" << quote(active_rx_test_id) << ",\"findings\":[";
    const char* sep = "";
    for (const auto& f : findings) {
        out << sep << "{\"name\":" << quote(f.name) << ",\"status\":" << quote(f.status)
            << ",\"value\":" << number(f.value) << ",\"limit\":" << number(f.limit)
            << ",\"margin\":" << number(f.margin) << '}';
        sep = ",";
    }
    out << "],\"lab_cases\":[";
    sep = "";
    for (const auto& test : lab_cases) {
        out << sep << quote(test);
        sep = ",";
    }
    return out.str() + "]}";
}

std::string RfRegulatoryOtaReport::to_html() const {
    std::ostringstream out;
    out << "<!doctype html><html lang=en><meta charset=utf-8><title>RF pre-screen</title>"
        << "<h1>RF pre-screen</h1><p><strong>prescreen_only: true &mdash; " << disclaimer
        << "</strong></p><p>" << html(profile) << " / " << html(operating_state) << " / "
        << html(dated_evidence_id) << "</p><p>Grant review only &mdash; " << html(dated_grant_id)
        << " " << html(grant_review) << "</p><p>" << html(service) << " " << html(active_rx_test_id)
        << "</p><table><thead><tr><th>Quantity</th><th>Status</th><th>Value</th><th>Limit</th>"
        << "<th>Margin</th></tr></thead><tbody>";
    for (const auto& f : findings)
        out << "<tr><td>" << html(f.name) << "</td><td>" << html(f.status) << "</td><td>"
            << number(f.value) << "</td><td>" << number(f.limit) << "</td><td>" << number(f.margin)
            << "</td></tr>";
    out << "</tbody></table><h2>Lab cases</h2><ol>";
    for (const auto& test : lab_cases) out << "<li>" << html(test) << "</li>";
    return out.str() + "</ol></html>";
}

}  // namespace kr
