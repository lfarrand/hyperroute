// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bench_bringup_copilot.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#ifndef _WIN32
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr::ai_bench {
namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
bool positive(double v) {
    return v > 0 && std::isfinite(v);
}

// Only generated numeric node IDs and validated numbers reach the solver.
// Anonymous files avoid named scratch paths and pipe backpressure.
std::vector<double> simulate(const std::string& deck, std::size_t count) {
#ifdef _WIN32
    (void)deck;
    (void)count;
    throw std::runtime_error("ngspice_unavailable");
#else
    using File = std::unique_ptr<FILE, int (*)(FILE*)>;
    File input(std::tmpfile(), std::fclose), output(std::tmpfile(), std::fclose);
    require(input && output && std::fwrite(deck.data(), 1, deck.size(), input.get()) == deck.size() &&
                std::fseek(input.get(), 0, SEEK_SET) == 0,
            "spice_io_error");
    posix_spawn_file_actions_t actions;
    require(posix_spawn_file_actions_init(&actions) == 0, "spawn_error");
    char engine[] = "ngspice", batch[] = "-b", no_init[] = "-n", locale[] = "LC_ALL=C";
    char* args[]{engine, no_init, batch, nullptr};
    char home[] = "HOME=/";
    char* env[]{locale, home, nullptr};
    pid_t pid{};
    bool started = !posix_spawn_file_actions_adddup2(&actions, fileno(input.get()), STDIN_FILENO) &&
                   !posix_spawn_file_actions_adddup2(&actions, fileno(output.get()), STDOUT_FILENO) &&
                   !posix_spawn_file_actions_adddup2(&actions, fileno(output.get()), STDERR_FILENO) &&
                   !posix_spawnp(&pid, engine, &actions, nullptr, args, env);
    posix_spawn_file_actions_destroy(&actions);
    require(started, "ngspice_unavailable");
    int status{};
    pid_t done;
    do {
        done = waitpid(pid, &status, 0);
    } while (done < 0 && errno == EINTR);
    require(done == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "ngspice_failed");
    std::rewind(output.get());
    std::vector<double> result;
    char line[512];
    while (std::fgets(line, sizeof(line), output.get())) {
        std::string_view text(line);
        require(text.find("Error") == text.npos && text.find("failed") == text.npos, "ngspice_failed");
        if (!text.starts_with("answer")) continue;
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        std::string label, equals;
        double value{};
        row >> label >> equals >> value;
        require(row && label == "answer" + std::to_string(result.size()) && equals == "=" &&
                    std::isfinite(value),
                "invalid_spice_result");
        result.push_back(value);
    }
    require(result.size() == count, "incomplete_spice_result");
    return result;
#endif
}

struct Topology {
    std::map<std::string, std::string> nodes{{"0", "0"}};
    std::map<std::string, std::string> pads;
    std::map<std::string, Component> parts;
    explicit Topology(const Circuit& board) {
        for (const auto& p : board.components) {
            require(!p.ref.empty() && parts.emplace(p.ref, p).second && !p.a.empty() && !p.b.empty() &&
                        p.a != p.b,
                    "invalid_component");
            for (const auto& net : {p.a, p.b})
                nodes.try_emplace(net, "n" + std::to_string(nodes.size()));
        }
        for (const auto& p : board.components) {
            if (p.part == Part::Ldo || p.part == Part::Subcircuit) {
                require(p.part == Part::Ldo && p.model && p.model->feedback != "0" &&
                            nodes.contains(p.model->feedback) && positive(p.model->reference_v) &&
                            positive(p.model->pass_ohm) && positive(p.model->gain_a_per_v) &&
                            positive(p.model->limit_a),
                        "missing_spice_model: " + p.ref);
            } else
                require(positive(p.value) && std::isfinite(p.ac_peak_v), "invalid_spice_model: " + p.ref);
        }
        for (const auto& pad : board.pads)
            require(!pad.pad_ref.empty() && !pad.layer.empty() && nodes.contains(pad.net) &&
                        !nodes.contains(pad.pad_ref) && pads.emplace(pad.pad_ref, pad.net).second,
                    "invalid_pad");
    }
    std::string resolve(Quantity q, const std::string& target) const {
        if (q == Quantity::TemperatureC) {
            require(parts.contains(target) && positive(parts.at(target).theta_ca) &&
                        (parts.at(target).part == Part::Resistor || parts.at(target).part == Part::Ldo),
                    "missing_thermal_model: " + target);
            return target;
        }
        auto name = pads.contains(target) ? pads.at(target) : target;
        require(nodes.contains(name) && name != "0", "unknown_net: " + target);
        return name;
    }
};

using Voltages = std::map<std::string, double>;

// With power removed the source is zeroed and the regulator pass element
// disabled. This models the meter's low-current resistance-to-ground test.
Voltages trial(const Topology& t, const Injection& fault, Quantity mode, const std::string& target = {},
               double hz = 0) {
    const bool off = mode == Quantity::ContinuityOhms, ac = mode == Quantity::ScopePeakVolts;
    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    deck << std::setprecision(17) << "Bench operating point\n";
    bool injected = false, driven = false;
    int index = 0;
    for (const auto& [ref, p] : t.parts) {
        auto a = t.nodes.at(p.a), b = t.nodes.at(p.b);
        double value = p.value;
        double limit = p.model ? p.model->limit_a : 0;
        ++index;
        if (ref == fault.ref) {
            injected = true;
            switch (fault.fault) {
            case Fault::ShortedCap:
                require(p.part == Part::Capacitor && positive(fault.value), "invalid_short");
                deck << "Rshort " << a << " " << b << " " << fault.value << "\n";
                break;
            case Fault::OpenFeedback:
                require(p.part == Part::Resistor &&
                            std::ranges::any_of(t.parts,
                                                [&](const auto& entry) {
                                                    const auto& regulator = entry.second;
                                                    if (regulator.part != Part::Ldo) return false;
                                                    const auto& fb = regulator.model->feedback;
                                                    return (p.a == fb &&
                                                            (p.b == regulator.b || p.b == "0")) ||
                                                           (p.b == fb && (p.a == regulator.b || p.a == "0"));
                                                }),
                        "invalid_open");
                continue;
            case Fault::ReversedDiode:
                require(p.part == Part::Diode, "invalid_diode");
                std::swap(a, b);
                break;
            case Fault::CurrentLimited:
                require(p.part == Part::Ldo && positive(fault.value) && fault.value < limit, "invalid_limit");
                limit = fault.value;
                break;
            case Fault::ColdJoint:
                require(positive(fault.value), "invalid_joint");
                deck << "Rjoint " << a << " joint " << fault.value << "\n";
                a = "joint";
                break;
            }
        }
        auto terminals = std::to_string(index) + " " + a + " " + b + " ";
        switch (p.part) {
        case Part::Supply:
            deck << "V" << terminals << (off ? 0 : value) << " AC " << p.ac_peak_v;
            driven |= positive(p.ac_peak_v);
            break;
        case Part::Resistor:
            deck << "R" << terminals << value;
            break;
        case Part::Capacitor:
            deck << "C" << terminals << value;
            break;
        case Part::Diode:
            deck << "D" << terminals << "dm" << index << "\n.model dm" << index << " D(IS=" << value << ")";
            break;
        case Part::Ldo: {
            const auto& m = *p.model;
            if (off) continue;
            deck << "B" << terminals << "I=min(" << limit << ",min(max(0," << m.gain_a_per_v << "*("
                 << m.reference_v << "-v(" << t.nodes.at(m.feedback) << "))),max(0,(v(" << a << ")-v(" << b
                 << "))/" << m.pass_ohm << ")))";
            break;
        }
        case Part::Subcircuit:
            throw std::runtime_error("missing_spice_model");
        }
        deck << "\n";
    }
    require(injected && (!ac || (driven && positive(hz))), "invalid_experiment");
    if (off) deck << "Imeter 0 " << t.nodes.at(target) << " 1u\n";
    deck << ".control\nset numdgt=15\n";
    if (ac)
        deck << "ac lin 1 " << hz << " " << hz << "\n";
    else
        deck << "op\n";
    std::vector<std::string> keys;
    for (const auto& [net, node] : t.nodes) {
        if (net == "0" || (!target.empty() && target != net)) continue;
        deck << "let answer" << keys.size() << " = " << (ac ? "mag(" : "") << "v(" << node << ")"
             << (ac    ? ")"
                 : off ? " / 1e-6"
                       : "")
             << "\nprint answer" << keys.size() << "\n";
        keys.push_back(net);
    }
    deck << ".endc\n.end\n";
    auto values = simulate(deck.str(), keys.size());
    Voltages result{{"0", 0}};
    for (std::size_t i = 0; i < keys.size(); ++i)
        result.emplace(keys[i], values[i]);
    return result;
}

double temperature(const Topology& t, const Hypothesis& h, const std::string& ref, double ambient) {
    const auto& p = t.parts.at(ref);
    const auto& v = h.dc_volts;
    const auto& f = h.injection;
    double drop = v.at(p.a) - v.at(p.b);
    const double joint = f.ref == ref && f.fault == Fault::ColdJoint ? f.value : 0;
    if (p.part == Part::Resistor) {
        const double amps = f.ref == ref && f.fault == Fault::OpenFeedback ? 0 : drop / (p.value + joint);
        return ambient + p.theta_ca * amps * amps * p.value;
    }
    const auto& m = *p.model;
    const double limit = f.ref == ref && f.fault == Fault::CurrentLimited ? f.value : m.limit_a;
    const double amps = std::max(0., std::min({limit, m.gain_a_per_v * (m.reference_v - v.at(m.feedback)),
                                               drop / (m.pass_ohm + joint)}));
    return ambient + p.theta_ca * amps * (drop - joint * amps);
}

// Equal priors among the retained single faults. A noiseless quantized
// reading partitions them into bins, so its entropy is the information gain.
void choose_probe(Diagnosis& out, const Circuit& c, const std::set<std::string>& measured) {
    for (const auto& pad : c.pads) {
        if (pad.accessible_on_top_or_bottom == Access::None || measured.contains(pad.net) || pad.net == "0")
            continue;
        NextProbe probe{pad, {}, 0};
        std::map<double, int> bins;
        for (const auto& h : out.hypotheses) {
            const auto v = h.dc_volts.at(pad.net);
            probe.expected_if_fault_v.push_back(v);
            ++bins[std::round(v / c.probe_resolution_v)];
        }
        for (const auto& entry : bins) {
            double p = double(entry.second) / out.hypotheses.size();
            probe.information_bits -= p * std::log2(p);
        }
        if (probe.information_bits > 0 &&
            (!out.next_probe || probe.information_bits > out.next_probe->information_bits ||
             (probe.information_bits == out.next_probe->information_bits &&
              pad.pad_ref < out.next_probe->pad_ref)))
            out.next_probe = std::move(probe);
    }
}
} // namespace

Diagnosis diagnose(const Circuit& c, const std::vector<Reading>& readings) {
    Diagnosis out;
    try {
        Topology t(c);
        require(!readings.empty() && !c.candidates.empty() && positive(c.probe_resolution_v) &&
                    std::isfinite(c.ambient_c),
                "invalid_experiment");
        std::set<std::string> measured;
        std::vector<std::string> targets;
        for (const auto& r : readings) {
            require(std::isfinite(r.observed) && positive(r.sigma), "invalid_reading");
            targets.push_back(t.resolve(r.quantity, r.target));
            if (r.quantity == Quantity::DcVolts) measured.insert(targets.back());
            for (const auto& rating : c.ratings) {
                require(positive(rating.absolute_max), "invalid_rating");
                if (rating.quantity == r.quantity && t.resolve(r.quantity, rating.target) == targets.back() &&
                    std::abs(r.observed) > rating.absolute_max)
                    out.observed_overstress.push_back(rating.target);
            }
        }
        for (const auto& f : c.candidates) {
            require(std::isfinite(f.value), "invalid_fault");
            Hypothesis h{f, 0, {}, trial(t, f, Quantity::DcVolts), {}};
            for (std::size_t i = 0; i < readings.size(); ++i) {
                const auto& r = readings[i];
                const auto& target = targets[i];
                double predicted;
                if (r.quantity == Quantity::DcVolts)
                    predicted = h.dc_volts.at(target);
                else if (r.quantity == Quantity::TemperatureC)
                    predicted = temperature(t, h, target, c.ambient_c);
                else
                    predicted = trial(t, f, r.quantity, target, r.frequency_hz).at(target);
                const double error = predicted - r.observed;
                h.normalized_rms = std::hypot(h.normalized_rms, error / r.sigma);
                h.evidence.push_back({r, predicted, error});
                for (const auto& rating : c.ratings)
                    if (rating.quantity == r.quantity && t.resolve(r.quantity, rating.target) == target &&
                        std::abs(predicted) > rating.absolute_max)
                        h.exceeded_ratings.push_back(rating.target);
            }
            h.normalized_rms /= std::sqrt(readings.size());
            require(std::isfinite(h.normalized_rms), "invalid_residual");
            out.hypotheses.push_back(std::move(h));
        }
        std::ranges::sort(out.hypotheses, {}, [](const Hypothesis& h) {
            return std::tuple{h.normalized_rms, h.injection.ref, h.injection.fault, h.injection.value};
        });
        if (out.hypotheses.size() > 3) out.hypotheses.resize(3);
        choose_probe(out, c, measured);
        out.status = Status::Ranked;
    } catch (const std::runtime_error& e) {
        out.hypotheses.clear();
        out.diagnostic = e.what();
    }
    return out;
}
} // namespace kr::ai_bench
