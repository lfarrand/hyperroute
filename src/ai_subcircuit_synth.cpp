// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_subcircuit_synth.hpp"

#include "kr/capacitor_eol_aging.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <type_traits>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr::ai_subcircuit_synth {
namespace {
using namespace std;
constexpr double tau = 2 * numbers::pi;
bool filter(const Target& t) {
    return t.topology == Topology::SallenKeyLowPass;
}
bool buck(const Target& t) {
    return !filter(t) && t.topology != Topology::Ldo;
}
string number(double x, int precision = 15) {
    ostringstream out;
    out.imbue(locale::classic());
    out << setprecision(precision) << x;
    return out.str();
}
bool printable(const string& s) {
    return s.find_first_not_of(" ") != string::npos &&
           ranges::none_of(s, [](unsigned char c) { return c < 32 || c == 127; });
}
string location(const Citation& c) {
    string result = c.pdf_path + " p." + to_string(c.page_number) + " [";
    for (double v : c.bbox_pt)
        result += " " + number(v, 17);
    return result + " ] " + c.excerpt + (c.sha256.empty() ? "" : " sha256=" + c.sha256);
}
void require(bool ok, const string& message) {
    if (!ok) throw runtime_error(message);
}
bool positive(double x) {
    return isfinite(x) && x > 0;
}
bool nonnegative(double x) {
    return isfinite(x) && x >= 0;
}
double val(const Spec& s) {
    return s.value.value();
}

struct Evidence {
    vector<Citation> sources;
    template<class T>
    void check(const Cited<T>& field, const string& name, bool required = true, bool zero = false) {
        if (!field.value) {
            require(!required, "missing " + name);
            return;
        }
        const Citation& c = field.source;
        auto [x, y, u, v] = c.bbox_pt;
        const string prefix = name + " citation: ";
        require(printable(c.pdf_path) && (c.pdf_path.ends_with(".pdf") || c.pdf_path.ends_with(".PDF")),
                prefix + "pdf_path");
        require(c.page_number >= 1, prefix + "page_number");
        require(nonnegative(x) && nonnegative(y) && positive(u - x) && positive(v - y), prefix + "bbox_pt");
        require(printable(c.excerpt), prefix + "excerpt");
        require(c.sha256.empty() || (c.sha256.size() == 64 &&
                                     c.sha256.find_first_not_of("0123456789abcdefABCDEF") == string::npos),
                prefix + "sha256");
        if constexpr (is_same_v<T, double>)
            require(zero ? nonnegative(val(field)) : positive(val(field)),
                    "invalid " + name + " at " + location(c));
        if constexpr (is_same_v<T, string>) require(printable(*field.value), "empty " + name);
        if (ranges::find(sources, c) == sources.end()) sources.push_back(c);
    }
    void family(const Family& f, const string& name, double stress, bool needed = true) {
        check(f.footprint, name + ".footprint", needed);
        check(f.minimum, name + ".minimum", needed);
        check(f.maximum, name + ".maximum", needed);
        check(f.voltage_v, name + ".voltage", needed);
        if (needed) {
            require(val(f.minimum) <= val(f.maximum),
                    name + " reversed range at " + location(f.minimum.source));
            require(stress <= val(f.voltage_v), name + " voltage rating at " + location(f.voltage_v.source));
        }
    }
    void capacitor(const Capacitor& c, const string& name, double stress, unsigned years,
                   bool needed = true) {
        family(c.family, name, stress, needed);
        check(c.kind, name + ".kind", needed);
        check(c.esr_ohm, name + ".ESR", needed);
        check(c.ripple_rms_a, name + ".ripple_rms_a", needed);
        check(c.temperature_loss, name + ".temperature_loss", needed, true);
        bool ceramic = c.kind.value == Dielectric::ClassII, aluminium = c.kind.value == Dielectric::Aluminium;
        check(c.bias_loss, name + ".bias_loss", ceramic, true);
        check(c.loss_per_decade, name + ".loss_per_decade", ceramic, true);
        check(c.test_v_rms, name + ".test_v_rms", ceramic);
        check(c.rated_hours, name + ".rated_hours", aluminium);
        check(c.rated_c, name + ".rated_c", aluminium);
        check(c.thermal_k_per_w, name + ".thermal_k_per_w", aluminium);
        check(c.heating_interval_c, name + ".heating_interval_c", aluminium);
        check(c.end_loss, name + ".end_loss", aluminium, true);
        check(c.esr_multiplier, name + ".esr_multiplier", aluminium);
        check(c.life_years, name + ".life_years", aluminium);
        if (!needed) return;
        require(ceramic || aluminium || c.kind.value == Dielectric::Stable, name + " dielectric");
        require(val(c.temperature_loss) < 1, name + " temperature_loss");
        if (ceramic) {
            require(val(c.bias_loss) < 1, name + " bias_loss");
            require(val(c.test_v_rms) < 1, name + " requires a small-signal test below 1 V RMS");
        }
        if (aluminium) {
            require(years <= val(c.life_years), name + " life_years at " + location(c.life_years.source));
            require(val(c.esr_multiplier) >= 1 && val(c.end_loss) < 1, name + " end-of-life ESR or loss");
        }
    }
};

void limit(double actual, const Spec& maximum, const string& name) {
    require(actual <= val(maximum),
            name + " " + number(actual) + " > " + number(val(maximum)) + " at " + location(maximum.source));
}

struct Sources {
    Evidence ic, resistor, inductor, diode, ceramic, output;
};

Sources validate(const Datasheet& d, const Target& t) {
    Sources sources;
    auto& e = sources.ic;
    e.check(d.topology, "topology");
    require(d.topology.value == t.topology && t.topology >= Topology::SynchronousBuck &&
                t.topology <= Topology::SallenKeyLowPass,
            "topology mismatch at " + location(d.topology.source));
    e.check(d.part, "part");
    e.check(d.footprint, "footprint");
    set<string> roles{"VIN", "GND"};
    if (filter(t))
        roles.insert({"IN+", "IN-", "OUT"});
    else {
        roles.insert("FB");
        roles.insert(buck(t) ? "SW" : "OUT");
    }
    e.check(d.internal_compensation, "internal_compensation", !filter(t));
    if (!filter(t) && !*d.internal_compensation.value) roles.insert("COMP");
    set<string> numbers;
    for (const auto& item : d.pinout) {
        e.check(item, "pin " + (item.value ? item.value->role : string("?")));
        const Pin& p = *item.value;
        require(printable(p.number) && numbers.insert(p.number).second && roles.erase(p.role) == 1,
                "invalid or duplicate pin " + p.number + " " + p.role + " at " + location(item.source));
    }
    if (!roles.empty()) throw runtime_error("missing pin " + *roles.begin());
    require(t.attempts >= 1 && t.attempts <= 12 && t.years >= 1 && positive(t.vin) &&
                positive(t.phase_margin_deg) && positive(t.gain_margin_db) && positive(t.ripple_mv) &&
                positive(t.steady_error_mv) && positive(t.overshoot_mv) && positive(t.droop_mv) &&
                isfinite(t.ambient_c) && t.ambient_c >= -273.15,
            "invalid target or iteration budget");
    e.check(d.vin_min, "V_IN_min");
    e.check(d.vin_max, "V_IN_max");
    e.check(d.vin_abs_max, "V_IN_abs_max");
    e.check(d.vout_abs_max, "V_OUT_abs_max");
    e.check(d.iout_max, "I_OUT_max");
    e.check(d.iout_abs_max, "I_OUT_abs_max");
    limit(val(d.iout_max), d.iout_abs_max, "I_OUT_max > I_OUT_abs_max");
    limit(val(d.vin_min), d.vin_max, "V_IN_min exceeds V_IN_max");
    limit(val(d.vin_max), d.vin_abs_max, "V_IN_max > V_IN_abs_max");
    limit(t.vin, d.vin_abs_max, "V_IN > V_IN_abs_max");
    limit(t.vin, d.vin_max, "V_IN > V_IN_max");
    require(t.vin >= val(d.vin_min), "V_IN < V_IN_min at " + location(d.vin_min.source));
    const bool ldo = t.topology == Topology::Ldo;
    const bool internal = !filter(t) && *d.internal_compensation.value;
    e.check(d.v_fb, "V_FB", !filter(t));
    e.check(d.f_sw, "f_SW", buck(t));
    e.check(d.dropout_v, "dropout", ldo, true);
    e.check(d.gbw_hz, "GBW", filter(t));
    e.check(d.slew_v_per_s, "slew rate", filter(t));
    e.check(d.theta_ja, "theta_JA", !filter(t));
    e.check(d.tj_max, "T_j_max", !filter(t));
    e.check(d.buck_loss_w, "buck_loss_w", buck(t));
    e.check(d.error_gm_s, "error_gm_s", !filter(t));
    e.check(d.power_gm_s, "power_gm_s", !filter(t));
    e.check(d.current_pole_hz, "current_pole_hz", !filter(t));
    e.check(d.rc_ohm, "Rc", internal);
    e.check(d.cc_f, "Cc", internal);
    e.check(d.chf_f, "Chf", internal);
    e.check(d.esr_min, "ESR_min", ldo, true);
    e.check(d.esr_max, "ESR_max", ldo);
    if (ldo) limit(val(d.esr_min), d.esr_max, "ESR_min exceeds ESR_max");
    sources.inductor.check(d.isat_a, "Isat", buck(t));
    sources.inductor.check(d.irms_a, "Irms", buck(t));
    sources.resistor.check(d.resistor_w, "resistor_w");
    bool diode = t.topology == Topology::Buck;
    sources.diode.check(d.diode_part, "diode part", diode);
    sources.diode.check(d.diode_footprint, "diode footprint", diode);
    sources.diode.check(d.diode_reverse_v, "diode reverse", diode);
    sources.diode.check(d.diode_forward_a, "diode forward", diode);
    sources.diode.check(d.diode_drop_v, "diode drop", diode);
    if (filter(t)) {
        require(positive(t.cutoff_hz) && positive(t.q) && positive(t.gain) && t.gain >= 1 &&
                    positive(t.step_v) && positive(t.cutoff_tolerance) && t.cutoff_tolerance < 1 &&
                    positive(t.q_tolerance) && t.q_tolerance < 1 && positive(t.gain_tolerance) &&
                    t.gain_tolerance < 1 && nonnegative(t.max_peaking_db),
                "invalid filter target");
        require(val(d.gbw_hz) >= 20 * t.cutoff_hz * t.gain,
                "GBW < 20 * cutoff * gain at " + location(d.gbw_hz.source));
    } else {
        require(positive(t.vout) && t.vout < t.vin, "V_OUT must be below V_IN");
        require(t.vout > val(d.v_fb), "V_OUT <= V_FB at " + location(d.v_fb.source));
        require(positive(t.iout) && positive(t.step_a) && t.step_a < t.iout, "invalid I_OUT or load step");

        limit(t.iout, d.iout_max, "I_OUT > I_OUT_max");
        if (ldo) require(t.vin - t.vout >= val(d.dropout_v), "dropout at " + location(d.dropout_v.source));
        if (diode) limit(t.vin, d.diode_reverse_v, "diode reverse voltage");
    }
    double out = filter(t) ? t.step_v * t.gain : t.vout;
    limit(out, d.vout_abs_max, "V_OUT_abs_max");
    require(out < t.vin, "output exceeds supply");
    sources.inductor.family(d.inductor, "L", t.vin, buck(t));
    sources.resistor.family(d.resistor, "R", out);
    sources.ceramic.capacitor(d.ceramic, "ceramic", t.vin, t.years);
    require(d.ceramic.kind.value != Dielectric::Aluminium, "polar ceramic");
    sources.output.capacitor(d.output, "Cout", out, t.years, !filter(t));
    return sources;
}

double preferred(double value, const Family& f, bool resistance = false, bool round_up = false) {
    static constexpr int e96[] = {
        100, 102, 105, 107, 110, 113, 115, 118, 121, 124, 127, 130, 133, 137, 140, 143, 147, 150, 154, 158,
        162, 165, 169, 174, 178, 182, 187, 191, 196, 200, 205, 210, 215, 221, 226, 232, 237, 243, 249, 255,
        261, 267, 274, 280, 287, 294, 301, 309, 316, 324, 332, 340, 348, 357, 365, 374, 383, 392, 402, 412,
        422, 432, 442, 453, 464, 475, 487, 499, 511, 523, 536, 549, 562, 576, 590, 604, 619, 634, 649, 665,
        681, 698, 715, 732, 750, 768, 787, 806, 825, 845, 866, 887, 909, 931, 953, 976, 1000};
    static constexpr int e24[] = {100, 110, 120, 130, 150, 160, 180, 200, 220, 240, 270, 300, 330,
                                  360, 390, 430, 470, 510, 560, 620, 680, 750, 820, 910, 1000};
    require(positive(value), "non-finite or zero passive");
    double scale = pow(10, floor(log10(value)) - 2);
    const int* series = resistance ? e96 : e24;
    size_t i = 0, last = resistance ? 96 : 24;
    while (i < last && series[i] * scale < value * (1 - 1e-12))
        ++i;
    if (!round_up && i && value - series[i - 1] * scale < series[i] * scale - value) --i;
    double chosen = series[i] * scale;
    require(positive(chosen) && chosen >= val(f.minimum) * (1 - 1e-12) &&
                chosen <= val(f.maximum) * (1 + 1e-12),
            "passive " + number(chosen) + " outside cited family " + location(f.minimum.source));
    return chosen;
}

struct Effective {
    double fraction, esr;
};
Effective derate(const Capacitor& c, unsigned years, bool aged) {
    Effective a{1 - val(c.temperature_loss), val(c.esr_ohm)};
    if (c.kind.value == Dielectric::ClassII) {
        const CeramicCurve curve{1 - val(c.bias_loss), a.fraction, 100 * val(c.loss_per_decade),
                                 val(c.test_v_rms)};
        const auto fraction = aged_mlcc_f(1, curve, aged ? years * 8760.0 : 48.0);
        require(fraction.has_value(), "Invalid MLCC aging at " + location(c.loss_per_decade.source));
        a.fraction = *fraction;
    } else if (c.kind.value == Dielectric::Aluminium && aged) {
        a.fraction *= 1 - val(c.end_loss);
        a.esr *= val(c.esr_multiplier);
    }
    return a;
}

Design size_design(const Datasheet& d, const Target& t, unsigned attempt) {
    Design s;
    const auto& caps = d.ceramic.family;
    s.cin = preferred(100e-9, caps);
    double gain = filter(t) ? t.gain : t.vout / val(d.v_fb);
    if (gain > 1) {
        s.r_bot = preferred(10000, d.resistor, true);
        s.r_top = preferred((gain - 1) * s.r_bot, d.resistor, true);
        double current = (filter(t) ? t.step_v : val(d.v_fb)) / s.r_bot;
        limit(current * current * max(s.r_bot, s.r_top), d.resistor_w, "divider power");
    }
    if (filter(t)) {
        // Equal R Sallen-Key: Q = x / (2 - (K-1)x^2), x = sqrt(C1/C2).
        // Convert the requested half-power frequency to natural frequency.
        double x = 4 * t.q / (1 + sqrt(1 + 8 * t.q * t.q * (gain - 1)));
        double b = 1 / (t.q * t.q) - 2;
        double f0 = t.cutoff_hz / sqrt((sqrt(b * b + 4) - b) / 2);
        double c = 1 / (tau * f0 * 10000 * x) * pow(1.1, attempt - 1);
        double fraction =
            (derate(d.ceramic, t.years, false).fraction + derate(d.ceramic, t.years, true).fraction) / 2;
        s.c2 = preferred(c / fraction, caps);
        s.c1 = preferred(s.c2 * x * x, caps);
        s.r_filter = preferred(1 / (tau * f0 * sqrt(s.c1 * s.c2) * fraction), d.resistor, true);
        limit(t.step_v * t.step_v / s.r_filter, d.resistor_w, "filter resistor power");
        return s;
    }
    s.dissipation_w = buck(t) ? val(d.buck_loss_w) : (t.vin - t.vout) * t.iout;
    s.junction_c = t.ambient_c + s.dissipation_w * val(d.theta_ja);
    limit(s.junction_c, d.tj_max, "T_j > T_j_max");
    double fc = val(d.current_pole_hz) / 8;
    double cap = t.step_a / (tau * fc * min(t.droop_mv, t.overshoot_mv) * 1e-3);
    if (buck(t)) {
        double drop = t.topology == Topology::Buck ? val(d.diode_drop_v) : 0;
        double fs = val(d.f_sw), duty = (t.vout + drop) / (t.vin + drop);
        fc = min(fc, fs / 20);
        double volt_seconds = (t.vout + drop) * (1 - duty) / fs;
        s.inductance_h = preferred(volt_seconds / (0.3 * t.iout), d.inductor, false, true);
        double ripple = volt_seconds / s.inductance_h;
        s.peak_a = t.iout + ripple / 2;
        s.rms_a = hypot(t.iout, ripple / sqrt(12));
        limit(s.peak_a * 1.2, d.isat_a, "Isat with 20% reserve");
        limit(s.rms_a * 1.2, d.irms_a, "Irms with 20% reserve");
        limit(s.peak_a, d.iout_abs_max, "peak I_OUT_abs_max");
        if (t.topology == Topology::Buck) limit(s.peak_a, d.diode_forward_a, "diode forward current");
        // RMS current of the pulsed input minus its DC component. At the
        // output the bank sees the triangular inductor ripple.
        s.input_rms_a = sqrt(duty * ((1 - duty) * t.iout * t.iout + ripple * ripple / 12));
        s.output_rms_a = ripple / sqrt(12);
        limit(s.input_rms_a, d.ceramic.ripple_rms_a, "Cin RMS current");
        double input = t.iout * duty * (1 - duty) / (fs * 0.01 * t.vin);
        s.cin = preferred(input / derate(d.ceramic, t.years, true).fraction, caps, false, true);
        cap = max({cap, ripple / (8 * fs * 0.001 * t.ripple_mv),
                   t.step_a / (tau * fc * min(t.droop_mv, t.overshoot_mv) * 1e-3)});
    }
    s.parallel = attempt;
    s.cout = preferred(max(cap, val(d.output.family.minimum)), d.output.family, false, true);
    if (*d.internal_compensation.value) {
        s.rc = val(d.rc_ohm);
        s.cc = val(d.cc_f);
        s.chf = val(d.chf_f);
    } else {
        // Type II: cancel the nominal load pole, place the HF pole at 5 fc.
        double c = s.cout * s.parallel * derate(d.output, t.years, false).fraction;
        s.rc = preferred(tau * fc * c * gain / (val(d.error_gm_s) * val(d.power_gm_s)), d.resistor, true);
        double fraction = derate(d.ceramic, t.years, false).fraction;
        s.cc = preferred(c * t.vout / (t.iout * s.rc * fraction), caps);
        s.chf = preferred(1 / (tau * 5 * fc * s.rc * fraction), caps);
    }
    return s;
}

// One closed circuit for both analyses. A series AC perturbation at the
// summing junction gives error = 1/(1+T) without disturbing the DC bias.
struct Timing {
    double interval, step;
};
Timing timing(const Datasheet& d, const Target& t) {
    if (filter(t)) {
        require(positive(4 / t.cutoff_hz) && positive(0.005 / t.cutoff_hz), "invalid filter timing");
        return {4 / t.cutoff_hz, 0.005 / t.cutoff_hz};
    }
    double window = 80 / val(d.current_pole_hz);
    if (*d.internal_compensation.value) window = max(window, 10 * val(d.rc_ohm) * val(d.cc_f));
    if (buck(t)) window = max(window, 200 / val(d.f_sw));
    double step = buck(t) ? min(window / 500, 1 / (32 * val(d.f_sw))) : window / 1000;
    require(positive(window) && positive(step) && window / step <= 50000, "transient sampling budget");
    return {window, step};
}

string deck(const Datasheet& d, const Target& t, const Design& s, Run& run) {
    bool aged = run.corner == Corner::YearN;
    Effective small = derate(d.ceramic, t.years, aged);
    auto [w, dt] = timing(d, t);
    ostringstream o;
    o.imbue(locale::classic());
    o << setprecision(15) << "* HyperRoute " << (aged ? "Year-N" : "Day-1") << " closed-loop verification\n"
      << "Vrail vin 0 " << t.vin << "\nCin vin 0 " << s.cin * small.fraction << "\n"
      << "Vtest test 0 dc 0 ac 1\n";
    if (filter(t)) {
        run.effective_f = s.c2 * small.fraction;
        run.esr_ohm = small.esr;
        o << "Vsignal signal 0 dc 0 ac 0 pulse(0 " << t.step_v << " " << w << " " << dt << " " << dt << " "
          << 4 * w << " " << 8 * w << ")\n"
          << "R1 signal mid " << s.r_filter << "\nR2 mid plus " << s.r_filter << "\n"
          << "C1 mid a " << s.c1 * small.fraction << "\nRa a out " << small.esr << "\n"
          << "C2 plus b " << run.effective_f << "\nRb b 0 " << small.esr << "\n"
          << "Eerror err test plus " << (s.r_bot ? "fb" : "out") << " 1\n"
          << "Gop 0 amp err 0 " << tau * val(d.gbw_hz) * 1e-9 << "\nCamp amp 0 1e-9\n"
          << "Ramp amp 0 1e12\nEbuf stage 0 amp 0 1\nVcurrent stage out 0\n";
    } else {
        Effective out = derate(d.output, t.years, aged);
        run.effective_f = s.cout * s.parallel * out.fraction;
        run.esr_ohm = out.esr / s.parallel;
        if (s.output_rms_a / s.parallel > val(d.output.ripple_rms_a))
            run.violations.push_back("Cout RMS current " + number(s.output_rms_a / s.parallel) + " exceeds " +
                                     location(d.output.ripple_rms_a.source));
        if (t.topology == Topology::Ldo) {
            if (run.esr_ohm < val(d.esr_min))
                run.violations.push_back("ESR " + number(run.esr_ohm) + " below " +
                                         location(d.esr_min.source));
            if (run.esr_ohm > val(d.esr_max))
                run.violations.push_back("ESR " + number(run.esr_ohm) + " above " +
                                         location(d.esr_max.source));
        }
        if (aged && d.output.kind.value == Dielectric::Aluminium) {
            // Use the end-of-life ESR and the full qualified RMS current per can.
            const auto& c = d.output;
            const double interval = val(c.heating_interval_c);
            const auto heat = interval == 5 ? RippleHeating::HalvePer5C
                            : interval == 10 ? RippleHeating::HalvePer10C : RippleHeating::Unknown;
            const auto life = seal_life({val(c.rated_hours), val(c.rated_c), t.ambient_c,
                                         val(c.ripple_rms_a), out.esr, val(c.thermal_k_per_w),
                                         heat, val(c.life_years), {}});
            if (!life || life->outside_validity || life->years < t.years ||
                t.ambient_c + life->rise_c > val(c.rated_c))
                run.violations.push_back("Check seal life, ripple heating and ambient at " +
                                         location(c.life_years.source));
        }
        double factor = *d.internal_compensation.value ? 1 : small.fraction;
        o << "Vref ref 0 " << val(d.v_fb) << "\nEerror err test ref fb 1\n"
          << "Gea 0 comp err 0 " << val(d.error_gm_s) << "\nRdc comp 0 1e10\n"
          << "Rc comp z " << s.rc << "\nCc z 0 " << s.cc * factor << "\nChf comp 0 " << s.chf * factor << "\n"
          << "Rload out 0 " << t.vout / (t.iout - t.step_a) << "\n"
          << "Istep out 0 pulse(0 " << t.step_a << " " << w << " " << dt << " " << dt << " " << w << " "
          << 4 * w << ")\n"
          << "Resr out cap " << run.esr_ohm << "\nCout cap 0 " << run.effective_f << "\n"
          << "Vcurrent stage out 0\n";
        if (buck(t)) {
            // Averaged current servo with output feedforward and zero-mean
            // switched voltage across L. The same inductor carries the step.
            double drop = t.topology == Topology::Buck ? val(d.diode_drop_v) : 0;
            double period = 1 / val(d.f_sw), duty = (t.vout + drop) / (t.vin + drop),
                   edge = period * min(duty, 1 - duty) * 0.01;
            double k = tau * val(d.current_pole_hz) * s.inductance_h;
            o << "Cdec vin 0 " << preferred(100e-9, d.ceramic.family) * small.fraction
              << "\nEbase base 0 out 0 1\nEservo drive base comp 0 " << k * val(d.power_gm_s) << "\n"
              << "Hcurrent damp drive Vcurrent " << -k << "\n"
              << "Vpwm sw damp dc 0 pulse(" << -t.vout - drop << " " << t.vin - t.vout << " 0 " << edge << " "
              << edge << " " << period * duty - edge << " " << period << ")\nL1 sw stage " << s.inductance_h
              << "\n";
        } else {
            o << "Rpass comp pole 1e6\nCpass pole 0 " << 1e-6 / (tau * val(d.current_pole_hz))
              << "\nGpass 0 stage pole 0 " << val(d.power_gm_s) << "\n";
        }
    }
    if (s.r_bot) o << "Rtop out fb " << s.r_top << "\nRbot fb 0 " << s.r_bot << "\n";
    o << ".control\nset wr_singlescale\nset numdgt=15\nac dec 100 0.01 1e10\n"
      << "wrdata loop.dat v(err)\n";
    if (filter(t))
        o << "alter @vtest[acmag]=0\nalter @vsignal[acmag]=1\nac dec 100 0.01 1e10\nwrdata gain.dat v(out)\n";
    o << "tran " << dt << " " << 3 * w << " 0 " << dt << "\nwrdata step.dat v(out)"
      << " i(Vcurrent)" << (filter(t) ? "" : " v(out,cap)") << "\nquit\n.endc\n.end\n";
    return o.str();
}

#ifndef _WIN32
namespace fs = std::filesystem;
struct Scratch {
    fs::path path;
    ~Scratch() {
        error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void batch(const Options& options, const Run& run, const fs::path& path) {
    ofstream file(path / "deck.cir");
    file << run.netlist;
    file.close();
    require(file.good(), "cannot write simulation deck");
    auto binary = fs::absolute(options.binary);
    auto deadline = chrono::steady_clock::now() + chrono::milliseconds(options.timeout_ms);
    auto child = fork();
    require(child >= 0, "ngspice fork failed");
    if (child == 0) {
        if (chdir(path.c_str()) != 0) _exit(126);
        int log = open("log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (log < 0 || dup2(log, 1) < 0 || dup2(log, 2) < 0) _exit(126);
        char lang[] = "LC_ALL=C", home[] = "HOME=.", threads[] = "OMP_NUM_THREADS=1";
        char scratch[] = "TMPDIR=.";
        char* env[] = {lang, home, threads, scratch, nullptr};
        execle(binary.c_str(), "ngspice", "-n", "-b", "deck.cir", static_cast<char*>(nullptr), env);
        _exit(127);
    }
    int status = 0;
    while (true) {
        auto result = waitpid(child, &status, WNOHANG);
        if (result == child) break;
        require(result == 0 || errno == EINTR, "ngspice wait failed");
        if (chrono::steady_clock::now() >= deadline) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            throw runtime_error("ngspice timeout");
        }
        this_thread::sleep_for(chrono::milliseconds(2));
    }
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "ngspice launch or batch failed");
    ifstream log(path / "log");
    require(log.good(), "missing ngspice log");
    string line;
    while (getline(log, line)) {
        for (char& c : line)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        for (const char* token : {"error:", "error ", "failed", "aborted", "singular matrix",
                                  "timestep too small", "no convergence"})
            if (line.find(token) != string::npos) throw runtime_error("ngspice: " + line);
    }
}

struct Sample {
    double x{}, y{}, z{}, esr_drop{};
};
vector<Sample> read_samples(const fs::path& file, bool bank = false) {
    ifstream in(file);
    in.imbue(locale::classic());
    vector<Sample> rows;
    Sample p;
    while (in >> ws && !in.eof()) {
        require(bool(in >> p.x >> p.y >> p.z) && isfinite(p.x) && isfinite(p.y) && isfinite(p.z) &&
                    (rows.empty() || p.x > rows.back().x) && rows.size() < 500000,
                "invalid samples in " + file.filename().string());
        if (bank)
            require(bool(in >> p.esr_drop) && isfinite(p.esr_drop), "Missing capacitor voltage sample");
        rows.push_back(p);
    }
    require(in.eof() && rows.size() >= 100, "missing or truncated " + file.filename().string());
    return rows;
}

void bode(Metrics& m, const fs::path& file, bool loop) {
    auto rows = read_samples(file);
    require(rows.front().x <= 0.01001 && rows.back().x >= 9.99e9, "incomplete AC sweep");
    double last_db = 0, last_phase = 0, last_f = 0, base = 0;
    if (loop) {
        m.phase_margin_deg = INFINITY;
        m.gain_margin_db = INFINITY;
    }
    for (auto p : rows) {
        complex<double> h{p.y, p.z};
        if (loop) h = 1.0 / h - 1.0;
        double db = 20 * log10(abs(h)), phase = arg(h) * 360 / tau;
        require(isfinite(db) && isfinite(phase), "invalid AC response");
        if (!last_f) {
            base = db;
            if (loop)
                require(db > 0 && abs(phase) < 180, "loop not established");
            else
                m.gain = abs(h);
        } else {
            require(p.x / last_f < 1.03, "gap in AC sweep");
            phase = last_phase + remainder(phase - last_phase, 360);
            auto frequency = [&](double threshold) {
                return last_f * pow(p.x / last_f, (threshold - last_db) / (db - last_db));
            };
            if (loop) {
                if ((db <= 0) != (last_db <= 0)) {
                    double pm = 180 + last_phase - last_db * (phase - last_phase) / (db - last_db);
                    if (pm < m.phase_margin_deg) {
                        m.phase_margin_deg = pm;
                        m.crossover_hz = frequency(0);
                    }
                }
                if ((phase <= -180) != (last_phase <= -180)) {
                    double gm = -last_db + (180 + last_phase) * (db - last_db) / (phase - last_phase);
                    m.gain_margin_db = min(m.gain_margin_db, gm);
                }
            } else {
                // At -90 degrees the normalized second-order response equals Q.
                if (!m.q && phase <= -90 && last_phase > -90) {
                    double level = last_db + (-90 - last_phase) * (db - last_db) / (phase - last_phase);
                    m.q = pow(10, (level - base) / 20);
                }
                m.peaking_db = max(m.peaking_db, db - base);
                if (!m.cutoff_hz && db <= base - 3 && last_db > base - 3) m.cutoff_hz = frequency(base - 3);
            }
        }
        last_db = db;
        last_phase = phase;
        last_f = p.x;
    }
    if (loop) {
        require(m.crossover_hz > 0 && last_db < 0, "missing unity crossover");
        // No phase crossing in-band. Report only the measured stop-band
        // attenuation as a lower bound for these strictly proper models.
        if (!isfinite(m.gain_margin_db)) {
            m.gain_margin_lower_bound = true;
            m.gain_margin_db = -last_db;
        }
    } else
        require(m.cutoff_hz > 0, "missing -3 dB crossing");
}

void transient(Metrics& m, const fs::path& file, const Datasheet& d, const Target& t, double esr) {
    auto rows = read_samples(file, !filter(t));
    auto [w, dt] = timing(d, t);
    require(rows.front().x == 0 && rows.back().x >= 2.99999 * w, "incomplete transient");
    const double target = filter(t) ? t.step_v * t.gain : t.vout;
    array<double, 3> low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    double sum = 0, time = 0, bank_energy = 0;
    m.minimum_a = INFINITY;
    bool reached = false;
    Sample prev{};
    for (auto p : rows) {
        double h = p.x - prev.x;
        require(h <= 1.01 * dt, "gap in transient");
        if (filter(t) && h > 0) m.slew_v_per_s = max(m.slew_v_per_s, abs((p.y - prev.y) / h));
        // Integrate the squared voltage across the bank ESR over the entire step.
        bank_energy += h * (p.esr_drop * p.esr_drop + prev.esr_drop * prev.esr_drop) / 2;
        if (!filter(t) || p.x >= w) {
            m.overshoot_mv = max(m.overshoot_mv, (p.y - target) * 1000);
            reached |= p.y >= target;
            if (!filter(t) || reached || p.x >= 2 * w) m.droop_mv = max(m.droop_mv, (target - p.y) * 1000);
        }
        if (p.x >= 1.75 * w && p.x <= 2 * w) {
            sum += h * (p.z * p.z + prev.z * prev.z) / 2;
            time += h;
        }
        m.peak_a = max(m.peak_a, abs(p.z));
        m.minimum_a = min(m.minimum_a, p.z);
        if (p.x >= 2.75 * w ||
            (!filter(t) && ((p.x >= 0.75 * w && p.x < w) || (p.x >= 1.75 * w && p.x <= 2 * w)))) {
            int index = p.x < w ? 0 : p.x <= 2 * w ? 1 : 2;
            low[index] = min(low[index], p.y);
            high[index] = max(high[index], p.y);
        }
        prev = p;
    }
    m.rms_a = sqrt(sum / time);
    m.bank_rms_a = sqrt(bank_energy / rows.back().x) / esr;
    for (int i = filter(t) ? 2 : 0; i < 3; ++i) {
        require(high[i] >= low[i], "missing steady-state samples");
        m.ripple_mv = max(m.ripple_mv, (high[i] - low[i]) * 1000);
        m.steady_error_mv = max(m.steady_error_mv, abs((high[i] + low[i]) / 2 - target) * 1000);
    }
}

Simulation simulate(const Options& options, const Run& run, const Datasheet& d, const Target& t) {
    string pattern = (fs::temp_directory_path() / "kr-loop-XXXXXX").string();
    require(mkdtemp(pattern.data()) != nullptr, "ngspice temporary directory failed");
    Scratch dir{pattern};
    batch(options, run, dir.path);
    Metrics m;
    bode(m, dir.path / "loop.dat", true);
    if (filter(t)) bode(m, dir.path / "gain.dat", false);
    transient(m, dir.path / "step.dat", d, t, run.esr_ohm);
    return {m, {}};
}
#else
Simulation simulate(const Options&, const Run&, const Datasheet&, const Target&) {
    return {nullopt, "POSIX ngspice runner unavailable"};
}
#endif

void gate(Run& run, const Datasheet& d, const Target& t, const Design& design) {
    const auto& sim = run.simulation;
    if (!sim.failure.empty() || !sim.measured) {
        run.violations.push_back(sim.failure.empty() ? "no measurements" : sim.failure);
        return;
    }
    const Metrics& m = *sim.measured;
    auto check = [&](const string& name, double x, double threshold, bool minimum = false) {
        if (!isfinite(x) || (!minimum && x < 0))
            run.violations.push_back("invalid " + name + " " + number(x));
        else if (!(minimum ? x >= threshold : x <= threshold))
            run.violations.push_back(name + " " + number(x) + (minimum ? " < " : " > ") + number(threshold));
    };
    check("phase margin deg", m.phase_margin_deg, max(55.0, t.phase_margin_deg), true);
    check("gain margin dB", m.gain_margin_db, t.gain_margin_db, true);
    if (!positive(m.peak_a) || !nonnegative(m.rms_a) || m.rms_a > m.peak_a || !isfinite(m.minimum_a))
        run.violations.emplace_back("invalid current measurements");
    if (!positive(m.crossover_hz)) run.violations.emplace_back("invalid crossover");
    check("ripple mV", m.ripple_mv, t.ripple_mv);
    check("steady error mV", m.steady_error_mv, t.steady_error_mv);
    check("droop mV", m.droop_mv, t.droop_mv);
    check("overshoot mV", m.overshoot_mv, t.overshoot_mv);
    double high = (filter(t) ? t.step_v * t.gain : t.vout) + m.overshoot_mv / 1000;
    check("V_OUT_abs_max", high, val(d.vout_abs_max));
    check("supply headroom", high, t.vin);
    check("R voltage", high, val(d.resistor.voltage_v));
    if (filter(t)) {
        check("slew V/s", m.slew_v_per_s, val(d.slew_v_per_s));
        check("cutoff relative error", abs(m.cutoff_hz / t.cutoff_hz - 1), t.cutoff_tolerance);
        check("passband gain relative error", abs(m.gain / t.gain - 1), t.gain_tolerance);
        check("Q relative error", abs(m.q / t.q - 1), t.q_tolerance);
        check("output current", m.peak_a, val(d.iout_max));
        check("peaking dB", m.peaking_db, t.max_peaking_db);
    } else {
        check("Cout voltage", high, val(d.output.family.voltage_v));
        check("Cout RMS current", m.bank_rms_a / design.parallel, val(d.output.ripple_rms_a));
        check("peak I_OUT_abs_max", m.peak_a, val(d.iout_abs_max));
        if (buck(t)) {
            check("Isat with reserve", 1.2 * m.peak_a, val(d.isat_a));
            check("Irms with reserve", 1.2 * m.rms_a, val(d.irms_a));
            check("sampled crossover", m.crossover_hz, val(d.f_sw) / 2);
            if (t.topology == Topology::Buck) {
                check("diode forward", m.peak_a, val(d.diode_forward_a));
                check("continuous conduction", m.minimum_a, 0, true);
            }
        } else
            check("dropout", high + val(d.dropout_v), t.vin);
    }
}

string net(const Pin& p, const Target& t) {
    if (p.role == "OUT") return "VOUT";
    if (p.role == "IN+") return "PLUS";
    if (p.role == "IN-") return t.gain == 1 ? "VOUT" : "FB";
    return p.role;
}

void populate(Result& result, const Datasheet& d, const Target& t, const Sources& evidence, size_t corner) {
    const Design& s = result.design;
    const auto& history = result.history;
    const auto& m = *history[history.size() - 2 + corner].simulation.measured;
    const double peak = max(s.peak_a, m.peak_a), rms = max(s.rms_a, m.rms_a);
    const double high = (filter(t) ? t.gain * t.step_v : t.vout) + m.overshoot_mv / 1000;
    size_t index = 0;
    auto add = [&](string ref, string value, const Cited<string>& package, const Spec& rating, double load,
                   vector<Pin> pins, Placement position) {
        require(nonnegative(load) && load <= 1, "overloaded " + ref);
        if (corner == 1) {
            auto& part = result.bom.at(index++);
            part.corner_margin[1] = 1 - load;
            part.derated_margin = min(part.derated_margin, 1 - load);
            return;
        }
        position.refdes = ref;
        result.cluster.push_back(position);
        // Keep unrelated component PDFs out of each BOM entry. The family
        // bounds qualify the chosen standard value and the IC data drives sizing.
        auto selected = [&]() -> const Evidence& {
            switch (ref.front()) {
            case 'R':
                return evidence.resistor;
            case 'D':
                return evidence.diode;
            case 'L':
                return evidence.inductor;
            case 'C':
                return pins.front().role == "VOUT" ? evidence.output : evidence.ceramic;
            default:
                return evidence.ic;
            }
        };
        Component c{ref, value, *package.value, val(rating), 1 - load, selected().sources,
                    {1 - load, 0}, std::move(pins)};
        if (ref.front() != 'U') {
            for (const auto* spec :
                 {&d.f_sw, &d.v_fb, &d.gbw_hz, &d.iout_max, &d.current_pole_hz, &d.error_gm_s, &d.power_gm_s})
                if (spec->value && ranges::find(c.pdf_citations, spec->source) == c.pdf_citations.end())
                    c.pdf_citations.push_back(spec->source);
        }
        // Index the selected family's evidence first, retaining all inputs to sizing.
        auto first = ranges::find(c.pdf_citations, package.source);
        require(first != c.pdf_citations.end(), "missing footprint evidence for " + ref);
        iter_swap(c.pdf_citations.begin(), first);
        result.bom.push_back(std::move(c));
    };
    vector<Pin> pins;
    for (auto& pin : d.pinout)
        pins.push_back({pin.value->number, net(*pin.value, t)});
    double utilization = max(t.vin / val(d.vin_abs_max), high / val(d.vout_abs_max));
    if (filter(t))
        utilization = max(utilization, peak / val(d.iout_max));
    else
        utilization = max({utilization, peak / val(d.iout_abs_max), t.iout / val(d.iout_max)});
    add("U1", *d.part.value, d.footprint, d.vin_abs_max, utilization, pins, {});
    auto passive = [&](string ref, double v, const Family& f, string a, string b, double stress, double dx,
                       double dy, double rot) {
        double load = stress / val(f.voltage_v);
        string unit = " F";
        if (ref.front() == 'R') {
            unit = " ohm 1%";
            load = max(load, stress * stress / (v * val(d.resistor_w)));
        } else if (ref.front() == 'C') {
            if (a == "VIN") load = max(load, s.input_rms_a / val(d.ceramic.ripple_rms_a));
            if (a == "VOUT")
                load = max(load, max(s.output_rms_a, m.bank_rms_a) / (s.parallel * val(d.output.ripple_rms_a)));
        } else if (ref.front() == 'L') {
            unit = " H";
            load = max({load, peak / val(d.isat_a), rms / val(d.irms_a)});
        }
        require(load <= 1, "overloaded " + ref + " at " + location(f.voltage_v.source));
        add(ref, number(v, 6) + unit, f.footprint, f.voltage_v, load, {{"1", a}, {"2", b}},
            {"", dx, dy, rot});
    };
    const auto& ceramic = d.ceramic.family;
    passive("C1", s.cin, ceramic, "VIN", "GND", t.vin, -3, 0, 90);
    if (s.r_bot) {
        double fb = high * s.r_bot / (s.r_bot + s.r_top);
        passive("R1", s.r_top, d.resistor, "VOUT", "FB", high - fb, 2, 4, 90);
        passive("R2", s.r_bot, d.resistor, "FB", "GND", fb, -1, 4, 90);
    }
    if (filter(t)) {
        passive("R3", s.r_filter, d.resistor, "SIGNAL", "MID", high, -6, -4, 0);
        passive("R4", s.r_filter, d.resistor, "MID", "PLUS", high, -2, -4, 0);
        passive("C2", s.c1, ceramic, "MID", "VOUT", high, 2, -4, 0);
        passive("C3", s.c2, ceramic, "PLUS", "GND", high, -5, 3, 90);
        return;
    }
    if (buck(t)) {
        passive("L1", s.inductance_h, d.inductor, "SW", "VOUT", t.vin, 5, 0, 0);
        passive("C2", preferred(100e-9, ceramic), ceramic, "VIN", "GND", t.vin, -3, -4, 0);
        if (t.topology == Topology::Buck)
            add("D1", *d.diode_part.value, d.diode_footprint, d.diode_reverse_v,
                max(t.vin / val(d.diode_reverse_v), peak / val(d.diode_forward_a)),
                {{"1", "SW"}, {"2", "GND"}}, {"", 2, -4, 0});
    }
    if (!*d.internal_compensation.value) {
        double drive = peak / val(d.power_gm_s);
        passive("R3", s.rc, d.resistor, "COMP", "ZERO", drive, -4, 4, 90);
        passive("C3", s.cc, ceramic, "ZERO", "GND", drive, -7, 4, 90);
        passive("C4", s.chf, ceramic, "COMP", "GND", drive, -7, 0, 90);
    }
    for (unsigned i = 0; i < s.parallel; ++i)
        passive("C" + to_string(5 + i), s.cout, d.output.family, "VOUT", "GND", high,
                (buck(t) ? 10 : 6) + 8 * (i / 3),
                i % 3 == 0   ? 0
                : i % 3 == 1 ? 8
                             : -8,
                90);
}

string quote(const string& s) {
    string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

// Embed the library definitions so a child sheet can open independently.
// All pin ends and labels use a 50 mil grid. Internal nets are sheet-local.
string schematic(const vector<Component>& bom, const Datasheet& d, const Target& t) {
    ostringstream libs, body;
    libs.imbue(locale::classic());
    body.imbue(locale::classic());
    unsigned serial = 0;
    uint64_t seed = 14695981039346656037ULL;
    for (auto& c : bom)
        for (unsigned char ch : c.refdes + c.value + c.package)
            seed = (seed ^ ch) * 1099511628211ULL;
    auto uuid = [&] {
        ostringstream out;
        out.imbue(locale::classic());
        out << hex << setfill('0') << setw(8) << (seed >> 32) << "-" << setw(4) << ((seed >> 16) & 65535)
            << "-5" << setw(3) << (seed & 4095) << "-8000-" << setw(12) << ++serial;
        return out.str();
    };
    const string root = uuid(), font = "(font (size 1.27 1.27))", effects = "(effects " + font + ")";
    const string stroke = "(stroke (width 0.254) (type default)) (fill (type none))";
    auto label = [&](const string& name, double x, double y, bool left) {
        body << "(label " << quote(name) << " (at " << x << " " << y << " " << (left ? 180 : 0)
             << ") (effects " << font << " (justify " << (left ? "right" : "left") << " bottom)) (uuid "
             << uuid() << "))\n";
    };
    set<string> defined;
    for (size_t i = 0; i < bom.size(); ++i) {
        const auto& c = bom[i];
        char kind = c.refdes.front();
        bool ic = kind == 'U';
        bool polar = kind == 'C' && c.connections.front().role == "VOUT" &&
                     d.output.kind.value == Dielectric::Aluminium;
        string name = ic ? "Controller" : polar ? "C_Polarized" : string(1, kind);
        string id = (ic ? "HyperRoute:" : "Device:") + name;
        bool define = defined.insert(id).second;
        double x = 1.27 * (40 + 50 * (i % 5)), y = 1.27 * (40 + 25 * (i / 5));
        if (define) {
            libs << "(symbol " << quote(id)
                 << (ic ? " (pin_names (offset 0.5))" : " (pin_numbers (hide yes)) (pin_names (hide yes))")
                 << " (in_bom yes) (on_board yes)\n(property \"Reference\" \"" << kind << "\" (at 0 5 0) "
                 << effects << ")"
                 << "(property \"Value\" " << quote(name) << " (at 0 -5 0) " << effects << ")\n"
                 << "(symbol \"" << name << "_0_1\" ";
            auto line = [&](const string& points) {
                libs << "(polyline (pts " << points << ") " << stroke << ")";
            };
            if (ic)
                libs << "(rectangle (start -7.62 2.54) (end 7.62 " << -2.54 * c.connections.size() << ") "
                     << stroke << ")";
            if (kind == 'R') libs << "(rectangle (start -2.54 1.016) (end 2.54 -1.016) " << stroke << ")";
            if (kind == 'C') {
                line("(xy -0.635 -2.54) (xy -0.635 2.54)");
                line("(xy 0.635 -2.54) (xy 0.635 2.54)");
                if (polar) {
                    line("(xy -2 1) (xy -2 2)");
                    line("(xy -2.5 1.5) (xy -1.5 1.5)");
                }
            }
            if (kind == 'L') {
                for (int j = -2; j < 2; ++j)
                    libs << "(arc (start " << j * 1.27 << " 0) (mid " << (j + 0.5) * 1.27 << " 0.635) (end "
                         << (j + 1) * 1.27 << " 0) " << stroke << ")";
            }
            if (kind == 'D') {
                line("(xy -2.54 -2) (xy -2.54 2)");
                line("(xy 2.54 -2) (xy -2.54 0) (xy 2.54 2) (xy 2.54 -2)");
            }
            libs << ")\n(symbol \"" << name << "_1_1\" ";
        }
        body << "(symbol (lib_id " << quote(id) << ") (at " << x << " " << y
             << " 0) (unit 1) (in_bom yes) (on_board yes)"
             << " (uuid " << uuid() << ")\n";
        auto property = [&](const string& field, const string& value, double shift, bool hide) {
            body << "(property " << quote(field) << " " << quote(value) << " (at " << x << " " << y + shift
                 << " 0) (effects " << font << (hide ? " (hide yes)" : "") << "))\n";
        };
        property("Reference", c.refdes, -5, false);
        property("Value", c.value, ic ? 2.54 * c.connections.size() + 2.54 : 5, false);
        property("Footprint", c.package, 0, true);
        property("Datasheet", c.pdf_citations.front().pdf_path, 0, true);
        for (size_t k = 0; k < c.pdf_citations.size(); ++k)
            property("PDF " + to_string(k + 1), location(c.pdf_citations[k]), 0, true);
        for (const Pin& p : c.connections)
            body << "(pin " << quote(p.number) << " (uuid " << uuid() << "))";
        body << "(instances (project \"HyperRoute\" (path \"/" << root << "\" (reference " << quote(c.refdes)
             << ") (unit 1)))))\n";
        for (size_t j = 0; j < c.connections.size(); ++j) {
            const Pin& p = c.connections[j];
            string role = ic ? d.pinout[j].value->role : "~";
            bool output = role == "OUT" || role == "SW" || role == "COMP";
            bool left = ic ? !output : j == 0;
            double dx = (left ? -1 : 1) * (ic ? 10.16 : 5.08), dy = ic ? 2.54 * j : 0;
            if (define)
                libs << "(pin "
                     << (output                                           ? "output"
                         : ic && (role == "FB" || role.starts_with("IN")) ? "input"
                                                                          : "passive")
                     << " line (at " << dx << " " << -dy << " " << (left ? 0 : 180) << ") (length "
                     << (kind == 'C' ? 4.445 : 2.54) << ") (name " << quote(role) << " " << effects
                     << ") (number " << quote(p.number) << " " << effects << "))\n";
            label(p.role, x + dx, y + dy, left);
        }
        if (define) libs << "))\n";
    }
    // A root sheet has no parent to drive hierarchical labels. Give the
    // external nets a design prefix so different rails can share a project.
    const string prefix = "HR_" + root.substr(0, 8) + "_";
    int port = 0;
    for (string name : {"VIN", "GND", "VOUT", "SIGNAL"}) {
        if (name == "SIGNAL" && !filter(t)) continue;
        double y = 12.7 + 5.08 * port++;
        body << "(global_label " << quote(prefix + name) << " (shape " << (name == "VOUT" ? "output" : "input")
             << ") (at 50.8 " << y << " 180) (effects " << font << " (justify right)) (uuid " << uuid()
             << "))\n"
             << "(wire (pts (xy 50.8 " << y << ") (xy 60.96 " << y
             << ")) (stroke (width 0) (type default)) (uuid " << uuid() << "))\n";
        label(name, 60.96, y, false);
    }
    return "(kicad_sch (version 20250901) (generator \"HyperRoute\") (uuid " + root +
           ") (paper \"A3\")\n(lib_symbols\n" + libs.str() + ")\n" + body.str() +
           "(sheet_instances (path \"/\" (page \"1\"))))\n";
}

} // namespace

Result synthesize(const Datasheet& d, const Target& t, const Options& options) {
    Result result;
    try {
        Sources evidence = validate(d, t);
        for (unsigned i = 1; i <= t.attempts; ++i) {
            result.design = size_design(d, t, i);
            result.reasons.clear();
            for (Corner corner : {Corner::Day1, Corner::YearN}) {
                Run& run = result.history.emplace_back();
                run.attempt = i;
                run.corner = corner;
                run.netlist = deck(d, t, result.design, run);
                try {
                    run.simulation = options.execute ? options.execute(run) : simulate(options, run, d, t);
                } catch (const exception& ex) {
                    run.simulation.failure = ex.what();
                }
                gate(run, d, t, result.design);
                if (!run.simulation.measured || !run.simulation.failure.empty())
                    throw runtime_error((corner == Corner::Day1 ? "Day-1: " : "Year-N: ") + run.violations.back());
                for (const auto& issue : run.violations)
                    result.reasons.push_back((corner == Corner::Day1 ? "Day-1: " : "Year-N: ") + issue);
            }
            if (result.reasons.empty()) {
                populate(result, d, t, evidence, 0);
                populate(result, d, t, evidence, 1);
                require(!options.execute, "Test measurements cannot release a sheet. Run ngspice.");
                result.schematic = schematic(result.bom, d, t);
                result.status = Status::Verified;
                break;
            }
        }
    } catch (const exception& ex) {
        result.reasons.push_back(ex.what());
        result.schematic.clear();
        result.cluster.clear();
        result.bom.clear();
    }
    return result;
}
} // namespace kr::ai_subcircuit_synth
