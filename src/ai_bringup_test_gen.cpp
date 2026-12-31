// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bringup_test_gen.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <string_view>

namespace kr::bringup {
namespace {
bool face(const std::string& s) { return s == "F.Cu" || s == "B.Cu"; }

bool valid(Point p) {
    return std::abs(p.x_mm) < 1e6 && std::abs(p.y_mm) < 1e6;
}

bool geometry(const Board& b, const Layout& l) {
    if (!l.complete || l.outline.size() < 3 || !(l.diameter_mm > 0 && l.pitch_mm > 0 &&
        l.clearance_mm > 0 && l.edge_mm > 0) ||
        !std::isfinite(l.diameter_mm + l.pitch_mm + l.clearance_mm + l.edge_mm)) return false;
    for (auto point : l.outline)
        if (!valid(point)) return false;
    for (const auto& r : l.obstacles)
        if ((!r.layer.empty() && !face(r.layer)) || !valid(r.low) || !valid(r.high) ||
            r.low.x_mm > r.high.x_mm || r.low.y_mm > r.high.y_mm) return false;
    for (const auto& t : l.copper)
        if (!face(t.layer) || !b.nets.contains(t.net) || !valid(t.start) || !valid(t.end) ||
            !std::isfinite(t.width_mm) || t.width_mm <= 0) return false;
    for (const auto& [c, p] : b.pins)
        if (p.accessible && (!resolve(b, c, p.net) || !std::isfinite(p.accessible->pogo_diameter_mm) ||
                             p.accessible->pogo_diameter_mm < 0)) return false;
    return true;
}

double distance(Point p, Point a, Point z) {
    double dx = z.x_mm - a.x_mm, dy = z.y_mm - a.y_mm;
    double x = p.x_mm - a.x_mm, y = p.y_mm - a.y_mm;
    double length2 = dx * dx + dy * dy;
    double u = length2 == 0 ? 0 : std::clamp((x * dx + y * dy) / length2, 0., 1.);
    return std::hypot(x - u * dx, y - u * dy);
}

double edge_margin(const Layout& l, Point p, double radius) {
    double gap = std::numeric_limits<double>::infinity();
    bool inside = false;
    auto a = l.outline.back();
    for (auto z : l.outline) {
        if ((a.y_mm > p.y_mm) != (z.y_mm > p.y_mm) &&
            p.x_mm < a.x_mm + (p.y_mm - a.y_mm) * (z.x_mm - a.x_mm) / (z.y_mm - a.y_mm))
            inside = !inside;
        gap = std::min(gap, distance(p, a, z) - radius - l.edge_mm);
        a = z;
    }
    return inside ? gap : -1;
}

double margin(const Layout& l, const Landing& site, const std::vector<Probe>& probes) {
    const auto p = site.centre;
    double radius = l.diameter_mm / 2;
    double gap = edge_margin(l, p, radius);
    for (const auto& r : l.obstacles) {
        if (!r.layer.empty() && r.layer != site.layer) continue;
        double dx = p.x_mm - std::clamp(p.x_mm, r.low.x_mm, r.high.x_mm);
        double dy = p.y_mm - std::clamp(p.y_mm, r.low.y_mm, r.high.y_mm);
        gap = std::min(gap, std::hypot(dx, dy) - radius - l.clearance_mm);
    }
    for (const auto& t : l.copper)
        if (t.net != site.net && t.layer == site.layer)
            gap = std::min(gap, distance(p, t.start, t.end) - radius - t.width_mm / 2 - l.clearance_mm);
    for (const auto& probe : probes)
        if (probe.layer == site.layer)
            gap = std::min(gap, std::hypot(probe.x_mm - p.x_mm, probe.y_mm - p.y_mm) -
                                std::max(l.pitch_mm, radius + probe.pogo_diameter_mm / 2 + l.clearance_mm));
    return gap;
}

std::string decimal(double value) {
    char bytes[64];
    auto result = std::to_chars(bytes, bytes + sizeof bytes, value, std::chars_format::general);
    return {bytes, result.ptr};
}

constexpr std::string_view hex = "0123456789ABCDEF";
std::string quote(std::string_view value) {
    std::string s = "\"";
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') s += '\\';
        if (c < 32) {
            s += "\\u00";
            s += hex[c >> 4];
            s += hex[c & 15];
        } else s += static_cast<char>(c);
    }
    return s + "\"";
}

std::string label(const Anchor& a) {
    return a.contact.ref + "." + a.contact.pin + " " + a.net + " (" +
           decimal(a.probe.x_mm) + ", " + decimal(a.probe.y_mm) + " mm " + a.probe.layer + ")";
}

std::string escape(std::string_view value, bool url) {
    std::string result;
    for (unsigned char c : value) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (!url && (c == ' ' || c == ',' || c == '.'))) result += static_cast<char>(c);
        else if (url) {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        } else result += "&#" + std::to_string(c) + ";";
    }
    return result;
}

void render(Guide& g) {
    g.json = "[";
    g.markdown = "# First power-on\n\n";
    for (const auto& step : g.steps) {
        const auto& a = step.at;
        std::string link = "hyperroute://pin/" + escape(a.contact.ref, true) + "/" + escape(a.contact.pin, true);
        if (g.json.size() > 1) g.json += ",";
        g.json += "{\"stage\":" + std::to_string(static_cast<int>(step.stage)) +
                  ",\"action\":" + quote(step.action) + ",\"ref\":" + quote(a.contact.ref) +
                  ",\"pin\":" + quote(a.contact.pin) + ",\"net\":" + quote(a.net) +
                  ",\"x_mm\":" + decimal(a.probe.x_mm) + ",\"y_mm\":" + decimal(a.probe.y_mm) +
                  ",\"layer\":" + quote(a.probe.layer) + ",\"link\":" + quote(link) + "}";
        g.markdown += "1. [" + escape(label(a), false) + "](" + link + ") " + escape(step.action, false) + "\n";
    }
    g.json += "]";
}

std::string script(const std::vector<PowerCheck>& checks, const Guide& guide) {
    std::string data = "{\"steps\":" + guide.json + ",\"rails\":[";
    for (const auto& c : checks) {
        const auto& r = c.bounds;
        if (data.back() != '[') data += ",";
        data += "{\"sense\":" + quote(label(c.sense)) + ",\"input\":" +
                (c.input ? quote(label(*c.input)) : "null") + ",\"v\":" + decimal(r.nominal_v) +
                ",\"lo\":" + decimal(r.min_v) + ",\"hi\":" + decimal(r.max_v) +
                ",\"start\":" + decimal(r.initial_a) + ",\"limit\":" + decimal(r.limit_a) +
                ",\"ovp\":" + decimal(r.ovp_v) + ",\"ripple\":" + decimal(r.max_ripple_v) +
                ",\"ohms\":" + decimal(r.min_ground_ohms) + "}";
    }
    // Encode data separately. A board label cannot terminate a Python literal.
    std::string encoded;
    for (unsigned char c : data + "]}") {
        encoded += hex[c >> 4];
        encoded += hex[c & 15];
    }
    return R"PY(#!/usr/bin/env python3
"""Offline USB bench. One single-output PSU per input, in guide order.
Check the instrument command dialect, current and OVP operation before use.
Use a scope on channel 1, with triggering and coupling set for each test.
Run --simulate first. Never move a resistance probe on a powered board.
"""
import argparse
import json
import math
from contextlib import ExitStack

PLAN = json.loads(bytes.fromhex(")PY" + encoded + R"PY("))


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def program(psu, rail):
    start, limit, voltage, ovp = (rail[k] for k in ('start', 'limit', 'v', 'ovp'))
    check(0 < start <= limit < math.inf and
          0 < rail['lo'] <= voltage <= rail['hi'] < ovp < math.inf, 'unsafe bounds')
    psu.write('OUTP OFF')
    check(float(psu.query('OUTP?')) == 0, 'output still enabled')
    psu.write(f'CURR {start}')
    psu.write(f'VOLT:PROT {ovp}')
    psu.write('VOLT 0')
    for name, expected in [('CURR', start), ('VOLT:PROT', ovp), ('VOLT', 0)]:
        check(float(psu.query(name + '?')) == expected, name + ' readback failed')
    check(int(psu.query('SYST:ERR?').split(',')[0]) == 0, 'PSU setup failed')
    psu.write('OUTP ON')
    for i in range(1, 11):
        psu.write(f'VOLT {voltage * (i / 10)}')
        check(int(psu.query('SYST:ERR?').split(',')[0]) == 0, 'PSU ramp failed')
        current = float(psu.query('MEAS:CURR?'))
        check(0 <= current < start, 'current limit reached')
    check(rail['lo'] <= float(psu.query('MEAS:VOLT?')) <= rail['hi'], 'ramp voltage')
    psu.write(f'CURR {limit}')
    check(float(psu.query('CURR?')) == limit, 'current limit readback failed')


class Simulation:
    def __init__(self):
        self.values = {'SYST:ERR': '0', 'MEAS:CURR': '0'}

    def write(self, command):
        print(command)
        key, value = command.split()
        self.values[key] = {'ON': '1', 'OFF': '0'}.get(value, value)

    def query(self, command):
        if command == 'MEAS:VOLT?':
            return self.values['VOLT']
        return self.values[command.rstrip('?')]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--simulate', action='store_true')
    parser.add_argument('--psu', action='append', default=[])
    parser.add_argument('--dmm')
    parser.add_argument('--scope')
    args = parser.parse_args()
    inputs = [r for r in PLAN['rails'] if r['input']]
    with ExitStack() as stack:
        if args.simulate:
            supplies = [Simulation() for _ in inputs]
        else:
            names = args.psu + [args.dmm, args.scope]
            check(len(args.psu) == len(inputs) and len(set(names)) == len(names) and
                  all(n and n.startswith('USB') and n.endswith('::INSTR') for n in names),
                  'provide distinct local USB VISA instruments or --simulate')
            import pyvisa
            manager = pyvisa.ResourceManager()
            stack.callback(manager.close)

            def connect(name):
                instrument = manager.open_resource(name)
                stack.callback(instrument.close)
                instrument.timeout = 3000
                return instrument

            supplies = [connect(name) for name in args.psu]
            dmm, scope = connect(args.dmm), connect(args.scope)
        for psu in supplies:
            stack.callback(psu.write, 'OUTP OFF')
            psu.write('OUTP OFF')
            check(float(psu.query('OUTP?')) == 0, 'disconnect power')

        def prompt(message):
            print(message)
            if not args.simulate:
                check(input('Confirm probe and proceed [yes]: ') == 'yes', 'aborted')

        for step in PLAN['steps']:
            if step['stage'] == 0:
                prompt(step['action'])
        for r in PLAN['rails']:
            prompt('Power off, resistance to ground at ' + r['sense'])
            if not args.simulate:
                check(r['ohms'] <= float(dmm.query('MEAS:RES?')) < 1e30, 'ground resistance')
        prompt('Disconnect ohmmeter. Verify polarity, ground and PSU protections.')
        for psu, r in zip(supplies, inputs):
            prompt('Enable ' + r['input'])
            program(psu, r)
        for r in PLAN['rails']:
            prompt('DC voltage at ' + r['sense'])
            if not args.simulate:
                check(r['lo'] <= float(dmm.query('MEAS:VOLT:DC?')) <= r['hi'], 'rail voltage')
            prompt('AC ripple at ' + r['sense'])
            if not args.simulate:
                check(0 <= float(scope.query('MEAS:VPP? CHAN1')) <= r['ripple'], 'ripple')
        for step in PLAN['steps']:
            if step['stage'] >= 5:
                prompt(step['action'] + ' at ' + step['ref'] + '.' + step['pin'] + ' ' + step['net'])
                if not args.simulate:
                    check(0 < float(scope.query('MEAS:VPP? CHAN1')) < 1e30, 'no signal activity')


if __name__ == '__main__':
    main()
)PY";
}
} // namespace

Guide generate(const Board& b, const Database& db, const std::vector<Firmware>& files) {
    Guide g;
    auto report = analyse(b, db, files);
    for (const auto& f : report.findings) g.refusals.push_back(f.code + " " + f.detail);
    if (!g.refusals.empty()) return g;
    const auto& checks = report.checklist;
    if (checks.empty() || !checks.front().input) {
        g.refusals.push_back("Missing supply connector");
        return g;
    }
    const auto& ground = checks.front().ground;
    g.steps.push_back({Stage::continuity, ground, "Power off. Verify ground continuity at " + label(ground)});
    for (const auto& c : checks)
        g.steps.push_back({Stage::resistance, c.sense, "Power off. Check at least " +
                           decimal(c.bounds.min_ground_ohms) + " ohms to " + label(ground)});
    for (const auto& c : checks) {
        const auto& r = c.bounds;
        if (c.input)
            g.steps.push_back({Stage::ramp, *c.input, "Set OVP " + decimal(r.ovp_v) +
                               " V. Limit to " + decimal(r.initial_a) + " A. Ramp from zero to " +
                               decimal(r.nominal_v) + " V. Do not exceed " + decimal(r.limit_a) + " A."});
    }
    for (const auto& c : checks) {
        g.steps.push_back({Stage::voltage, c.sense, "Check " + decimal(c.bounds.min_v) + " to " +
                           decimal(c.bounds.max_v) + " V DC"});
        g.steps.push_back({Stage::ripple, c.sense, "Check ripple at most " +
                           decimal(c.bounds.max_ripple_v) + " V peak to peak"});
    }
    for (auto phase : {Stage::clock, Stage::reset, Stage::bus}) {
        for (const auto& [name, net] : b.nets) {
            if (net.kind == Kind::other || net.kind == Kind::ground || net.kind == Kind::power) continue;
            Stage stage = net.kind == Kind::clock ? Stage::clock :
                          net.kind == Kind::reset ? Stage::reset : Stage::bus;
            if (stage != phase) continue;
            auto pin = std::find_if(report.verified.begin(), report.verified.end(),
                                    [&](const auto& a) { return b.pins.at(a.contact).net == name; });
            std::optional<Anchor> probe;
            for (const auto& [c, p] : b.pins)
                if (p.net == name && (probe = resolve(b, c, name))) break;
            if (!probe || (stage == Stage::bus && pin == report.verified.end())) {
                g.refusals.push_back("No accessible probe or verified pin for " + name);
                continue;
            }
            std::string action = stage == Stage::clock ? "Check oscillator activity" :
                                 stage == Stage::reset ? "Capture reset assertion and release" :
                                 "Exercise bus and check transitions";
            switch (net.kind) {
            case Kind::uart: action = "Send a UART test frame and check start and stop bits"; break;
            case Kind::i2c: action = "Read a known I2C register and check ACK and idle high"; break;
            case Kind::spi: action = "Read a known SPI register and check clock and data edges"; break;
            case Kind::swd: action = "Read SWD IDCODE and check clock and turnaround"; break;
            case Kind::jtag: action = "Run a JTAG IDCODE scan and check transitions"; break;
            default: break;
            }
            if (pin != report.verified.end())
                action += " " + pin->signal + " on " + pin->port + " AF" + std::to_string(pin->af);
            g.steps.push_back({stage, *probe, action});
        }
    }
    if (!g.refusals.empty()) {
        g.steps.clear();
        return g;
    }
    render(g);
    g.python = script(checks, g);
    return g;
}

double Coverage::fraction() const {
    auto total = covered.size() + uncovered.size();
    return total == 0 ? 0 : static_cast<double>(covered.size()) / static_cast<double>(total);
}

Coverage audit(const Board& b, const Layout& l) {
    Coverage result;
    result.geometry_valid = geometry(b, l);
    std::vector<Probe> probes;
    if (result.geometry_valid) {
        for (const auto& [c, p] : b.pins) {
            if (!p.accessible || p.accessible->pogo_diameter_mm <= 0) continue;
            auto probe = *p.accessible;
            bool fits = std::none_of(probes.begin(), probes.end(), [&](const Probe& other) {
                return probe.layer == other.layer &&
                       std::hypot(probe.x_mm - other.x_mm, probe.y_mm - other.y_mm) < l.pitch_mm;
            });
            if (fits && probe.pogo_diameter_mm >= l.diameter_mm && b.nets.at(p.net).kind != Kind::other &&
                edge_margin(l, {probe.x_mm, probe.y_mm}, probe.pogo_diameter_mm / 2) >= 0)
                result.covered.emplace(p.net, *resolve(b, c, p.net));
            probes.push_back(probe);
        }
    }
    for (const auto& [name, net] : b.nets) {
        if (net.kind == Kind::other || result.covered.contains(name)) continue;
        result.uncovered.push_back(name);
        if (!result.geometry_valid) continue;
        std::optional<Proposal> best;
        for (const auto& t : l.copper) {
            if (t.net != name) continue;
            // Bounded search. Lack of a proposal does not prove infeasibility.
            for (int i = 0; i <= 32; ++i) {
                Point p{std::lerp(t.start.x_mm, t.end.x_mm, i / 32.0),
                        std::lerp(t.start.y_mm, t.end.y_mm, i / 32.0)};
                Landing site{name, t.layer, p};
                double gap = margin(l, site, probes);
                if (gap >= 0 && (!best || gap > best->margin_mm))
                    best = Proposal{site, l.diameter_mm, gap};
            }
        }
        if (best) {
            const auto& site = best->site;
            probes.push_back({site.centre.x_mm, site.centre.y_mm, site.layer, l.diameter_mm});
            result.proposals.push_back(*best);
        }
    }
    return result;
}

} // namespace kr::bringup
