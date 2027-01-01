// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bringup_test_gen.hpp"

#include "kr/placement_io.hpp"
#include "test_fixture.hpp"

#include <algorithm>
#include <stdexcept>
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
        data += "{\"net\":" + quote(r.net) + ",\"after\":" + quote(r.requires_rail) +
                ",\"sense\":" + quote(label(c.sense)) + ",\"input\":" +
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
"""Use one local USB supply per input, in guide order.
Check the SCPI commands on a dummy load first. Use supplies with automatic
OVP on VOLT:PROT. Set the hardware trips before you connect the board.
Use one scope channel per rail for a single sequence capture. Set each
trigger threshold to the minimum good voltage. Use channel 1 for ripple
and bus tests. Run --simulate first.
"""
import argparse
import json
import math
import re
from contextlib import ExitStack

PLAN = json.loads(bytes.fromhex(")PY" + encoded + R"PY("))


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def healthy(device):
    check(int(device.query('SYST:ERR?').split(',')[0]) == 0, 'instrument fault')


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
    healthy(psu)
    check(float(psu.query('VOLT:PROT:TRIP?')) == 0, 'OVP trip')
    psu.write('OUTP ON')
    for i in range(1, 11):
        target = voltage * (i / 10)
        psu.write(f'VOLT {target}')
        healthy(psu)
        check(float(psu.query('VOLT:PROT:TRIP?')) == 0, 'OVP trip')
        check(0 <= float(psu.query('MEAS:CURR?')) < start, 'current trip')
        measured = float(psu.query('MEAS:VOLT?'))
        check(max(0, target - (voltage - rail['lo'])) <= measured <=
              min(rail['hi'], target + (rail['hi'] - voltage)), 'ramp voltage')
    psu.write(f'CURR {limit}')
    check(float(psu.query('CURR?')) == limit, 'current limit readback failed')
    healthy(psu)


class Simulation:
    def __init__(self):
        self.values = {'SYST:ERR': '0', 'MEAS:CURR': '0', 'VOLT:PROT:TRIP': '0'}

    def write(self, command):
        print(command)
        if command == 'SING':
            return
        key, value = command.split()
        self.values[key] = {'ON': '1', 'OFF': '0'}.get(value, value)

    def query(self, command):
        if command == 'MEAS:VOLT?':
            return self.values['VOLT']
        return self.values[command.rstrip('?')]


def reading(device, command, simulated):
    if isinstance(device, Simulation):
        device.values[command.rstrip('?')] = simulated
    return float(device.query(command))


def run(supplies, dmm, scope, prompt):
    rails = PLAN['rails']
    with ExitStack() as stack:
        for psu in supplies:
            stack.callback(psu.write, 'OUTP OFF')
        for psu in supplies:
            psu.write('OUTP OFF')
            check(float(psu.query('OUTP?')) == 0, 'disconnect power')
        check(len(supplies) == sum(bool(r['input']) for r in rails), 'supply count')
        prompt(PLAN['steps'][0]['action'])
        for r in rails:
            prompt('Power off. Check resistance to ground at ' + r['sense'])
            check(r['ohms'] <= reading(dmm, 'MEAS:RES?', r['ohms']) < 1e30, 'ground resistance')
            healthy(dmm)
        prompt('Disconnect the ohmmeter. Check polarity, ground and PSU protection.')
        channels = {}
        for i, r in enumerate(rails, 1):
            channels[r['net']] = i
            if r['after']:
                check(r['after'] in channels and channels[r['after']] < i, 'rail order')
        sequence = any(r['after'] for r in rails)
        if sequence:
            for i, r in enumerate(rails, 1):
                prompt(f"Set CHAN{i} at {r['sense']} for a rising edge at {r['lo']} V")
            scope.write('SING')
            healthy(scope)
        inputs = iter(supplies)
        for r in rails:
            if r['input']:
                prompt('Enable ' + r['input'])
                program(next(inputs), r)
            prompt('Check DC voltage at ' + r['sense'])
            check(r['lo'] <= reading(dmm, 'MEAS:VOLT:DC?', r['v']) <= r['hi'], 'rail voltage')
            healthy(dmm)
        for r in rails:
            if r['after']:
                a, b = channels[r['after']], channels[r['net']]
                delay = reading(scope, f'MEAS:DELT? CHAN{a},CHAN{b}', 0.001)
                check(0 < delay < 1e30, 'power sequence')
                healthy(scope)
        for r in rails:
            prompt('Set CHAN1 for AC ripple at ' + r['sense'])
            check(0 <= reading(scope, 'MEAS:VPP? CHAN1', 0) <= r['ripple'], 'ripple')
            healthy(scope)
        for step in PLAN['steps']:
            if step['stage'] >= 5:
                prompt(f"Set CHAN1 at {step['ref']}.{step['pin']} {step['net']}. " + step['action'])
                check(0 < reading(scope, 'MEAS:VPP? CHAN1', 1) < 1e30, 'no signal activity')
                if step['stage'] == 7:
                    for edge in ('RISE', 'FALL'):
                        check(0 < reading(scope, f'MEAS:{edge}? CHAN1', 1e-6) < 1e30, 'missing bus edge')
                healthy(scope)
                prompt('Confirm the captured signal and the test result.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--simulate', action='store_true')
    parser.add_argument('--psu', action='append', default=[])
    parser.add_argument('--dmm')
    parser.add_argument('--scope')
    args = parser.parse_args()
    inputs = [r for r in PLAN['rails'] if r['input']]
    if args.simulate:
        run([Simulation() for _ in inputs], Simulation(), Simulation(), print)
        return
    names = args.psu + [args.dmm, args.scope]
    check(len(args.psu) == len(inputs) and len(set(names)) == len(names) and
          all(n and re.fullmatch(r'USB[0-9]*(?:::[A-Za-z0-9_.-]+){3,4}::INSTR', n) for n in names),
          'use separate local USB VISA instruments or --simulate')
    import pyvisa
    with ExitStack() as stack:
        manager = pyvisa.ResourceManager()
        stack.callback(manager.close)

        def connect(name):
            instrument = manager.open_resource(name)
            stack.callback(instrument.close)
            instrument.timeout = 3000
            return instrument

        def prompt(message):
            print(message)
            check(input('Confirm and continue [yes] ') == 'yes', 'aborted')

        run([connect(name) for name in args.psu], connect(args.dmm), connect(args.scope), prompt)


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
        std::string action = "Check " + decimal(r.min_v) + " to " + decimal(r.max_v) + " V DC.";
        if (!r.requires_rail.empty()) action += " Check that " + r.requires_rail + " became stable first.";
        g.steps.push_back({Stage::voltage, c.sense, action});
    }
    for (const auto& c : checks) {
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

namespace {
// The user selects the probe face. The PCB supplies the position and mask.
bool exposed(const KiCadPcb& pcb, const KiCadFootprint& fp, const KiCadPad& pad,
             const KiCadSExpr& node, const std::string& side) {
    const auto* layers = node.find("layers");
    if (!layers || !face(side) || !pad.on_layer(side) || node.find("padstack") ||
        node.find("remove_unused_layers") || !node.find("at") || !node.find("size") ||
        (pad.pad_type != "smd" && pad.pad_type != "connect" && pad.pad_type != "thru_hole") ||
        (pad.pad_shape != "circle" && pad.pad_shape != "rect" && pad.pad_shape != "oval" &&
         pad.pad_shape != "roundrect") || pad.drill_offset_um.x != 0 || pad.drill_offset_um.y != 0)
        return false;
    double margin_um = 0;
    for (const auto* item : {pcb.root.find("setup"), &pcb.root.items.at(fp.top_level_index), &node}) {
        if (!item) continue;
        const auto key = item->head() == "setup" ? "pad_to_mask_clearance" : "solder_mask_margin";
        if (auto* m = item->find(key)) margin_um = 1000 * m->number_at(1);
    }
    if (!(std::min(pad.size_um.x, pad.size_um.y) + 2 * std::min(margin_um, 0.) >
          std::max(pad.drill_size_um.x, pad.drill_size_um.y))) return false;
    for (std::size_t i = 1; i < layers->size(); ++i) {
        const auto& layer = layers->atom_at(i);
        if (layer == "*.Mask" || layer == "F&B.Mask" || layer == (side == "F.Cu" ? "F.Mask" : "B.Mask"))
            return true;
    }
    return false;
}

std::string xy(Vec2 p) { return decimal(p.x / 1000) + "," + decimal(p.y / 1000); }

std::string canvas(const KiCadPcb& pcb, const PlacementBoard& board, const Guide& guide) {
    auto box = board.outline_bbox().inflated(2000);
    std::string html = R"(<!doctype html><meta charset="utf-8"><title>Bring-Up &amp; Smoke-Test Guide</title>
<style>body{font:16px/1.5 system-ui;margin:2rem;color:#132f38}main{display:flex;gap:2rem}
svg{width:55%;height:80vh;position:sticky;top:1rem;background:#eef4f2}
a{color:#005f82}li{padding:.4rem}li:has(a:focus){background:#fff2b8}
.probe{visibility:hidden;fill:none;stroke:#e73412;stroke-width:.25}
.probe:target{visibility:visible}</style><h1>Bring-Up &amp; Smoke-Test Guide</h1>
<p>Select a step to show the probe. View both faces from the front. All positions are in mm.</p>
<main><svg xmlns="http://www.w3.org/2000/svg" viewBox=")" +
        decimal(box.x0 / 1000) + " " + decimal(box.y0 / 1000) + " " +
        decimal((box.x1 - box.x0) / 1000) + " " + decimal((box.y1 - box.y0) / 1000) + "\">";
    for (const auto& ring : board.outlines) {
        html += "<polygon fill='#164d48' points='";
        for (auto p : ring) html += xy(p) + " ";
        html += "'/>";
    }
    for (const auto& track : pcb.segments)
        html += "<polyline stroke='#72a49c' stroke-width='" + decimal(track.width_um / 1000) +
                "' points='" + xy(track.start_um) + " " + xy(track.end_um) + "'/>";
    for (const auto& fp : pcb.footprints)
        for (const auto& p : fp.pads)
            html += "<circle transform='translate(" + xy(p.position_um) + ")' r='" +
                    decimal(std::min(p.size_um.x, p.size_um.y) / 2000) + "' fill='#f4cb70'/>";
    std::string list = "<ol>";
    for (std::size_t i = 0; i < guide.steps.size(); ++i) {
        const auto& step = guide.steps[i];
        const auto& p = step.at.probe;
        auto id = "probe" + std::to_string(i);
        html += "<circle class='probe' id='" + id + "' cx='" + decimal(p.x_mm) +
                "' cy='" + decimal(p.y_mm) + "' r='1'/>";
        list += "<li><a href='#" + id + "'>" + escape(label(step.at), false) + "</a><br>" +
                escape(step.action, false) + "</li>";
    }
    return html + "</svg>" + list + "</ol></main>";
}
} // namespace

Guide generate_on_pcb(std::string_view text, Board b, const Database& db, const std::vector<Firmware>& files) {
    Guide blocked;
    try {
        const auto pcb = read_kicad_pcb(text);
        const auto board = extract_placement_board(pcb);
        if (!board.has_outline()) throw std::invalid_argument("Supply the board outline.");
        std::set<Contact> seen;
        std::set<std::string> refs;
        std::size_t index = 0;
        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            const auto pads = node.find_all("pad");
            if (b.fitted.contains(fp.reference) &&
                (!refs.insert(fp.reference).second || !detail::fitted_for_test(pcb, fp) ||
                 !node.find("at") || pads.size() != fp.pads.size() || fp.value != b.fitted.at(fp.reference)))
                throw std::invalid_argument("Check the PCB part and BOM for " + fp.reference);
            for (std::size_t i = 0; i < fp.pads.size(); ++i, ++index) {
                const auto& pad = fp.pads[i];
                Contact c{fp.reference, pad.pad_number};
                if (!b.pins.contains(c)) continue;
                auto& pin = b.pins.at(c);
                if (!seen.insert(c).second || pin.net != pad.net_name || !refs.contains(c.ref))
                    throw std::invalid_argument("Check the pin and net for " + c.ref + "." + c.pin);
                if (!pin.accessible) continue;
                auto& p = *pin.accessible;
                if (!exposed(pcb, fp, pad, *pads.at(i), p.layer) || !board.inside_outline(pad.position_um))
                    throw std::invalid_argument("Check the probe face for " + c.ref + "." + c.pin);
                p = {pad.position_um.x / 1000, pad.position_um.y / 1000, p.layer, 0, index};
            }
        }
        if (seen.size() != b.pins.size()) throw std::invalid_argument("Resolve all PCB pins.");
        auto guide = generate(b, db, files);
        if (guide.refusals.empty()) guide.html = canvas(pcb, board, guide);
        return guide;
    } catch (const std::exception& error) {
        blocked.refusals.push_back(error.what());
        return blocked;
    }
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

namespace {
Point mm(Vec2 p) { return {p.x / 1000, p.y / 1000}; }

Layout layout_for(const KiCadPcb& pcb, const PlacementBoard& placement, const TestFixtureProfile& fixture) {
    Layout l;
    if (placement.outlines.size() != 1) throw std::invalid_argument("Supply one closed board outline.");
    for (auto p : placement.outlines.front()) l.outline.push_back(mm(p));
    l.pitch_mm = fixture.min_pitch_um / 1000;
    l.diameter_mm = std::max(l.diameter_mm, fixture.min_diameter_um / 1000);
    auto block = [&](Box box, std::string side = {}) {
        if (!box.empty()) l.obstacles.push_back({{box.x0 / 1000, box.y0 / 1000},
                                                {box.x1 / 1000, box.y1 / 1000}, side});
    };
    for (const auto& [side, tip] : fixture.probes) {
        l.diameter_mm = std::max(l.diameter_mm, 2 * tip.tip_radius_um / 1000);
        for (auto box : tip.keepouts_um) block(box, side);
    }
    for (const auto& part : placement.parts) {
        block(part.front_courtyard.bbox_um, "F.Cu");
        block(part.back_courtyard.bbox_um, "B.Cu");
        block(part.body_world.bbox_um, part.side == PlacementSide::Front ? "F.Cu" : "B.Cu");
    }
    for (const auto& cut : placement.cutouts) block(cut.bbox().inflated(l.edge_mm * 1000));
    for (const auto& area : placement.keepouts) block(area.bbox_um);
    for (const auto& zone : pcb.zones) block(zone.area().bbox());
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads) {
            block(pad.copper_shape_world().bbox().inflated(pad.effective_clearance_um(fp).value_or(0)));
            if (auto hole = pad.hole_shape_world()) block(hole->bbox());
        }
    for (const auto& via : pcb.vias) block(Shape::circle(via.position_um, via.size_um / 2).bbox());
    for (const auto& arc : pcb.arcs)
        for (const auto& chord : arc.chords(true))
            block(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2).bbox(), chord.layer);
    for (const auto& s : pcb.segments)
        if (face(s.layer))
            l.copper.push_back({s.net_name, s.layer, mm(s.start_um), mm(s.end_um), s.width_um / 1000});
    l.complete = true;
    return l;
}

std::string add_pad(const KiCadPcb& pcb, const Proposal& pad, const std::string& ref) {
    const auto& site = pad.site;
    const auto& p = site.centre;
    const auto d = decimal(pad.diameter_mm);
    const auto& side = site.layer;
    auto text = pcb.raw_text;
    text.insert(pcb.root.byte_end - 1,
        "\n (footprint \"TestPoint_Pad\" (layer \"" + side + "\") (at " + decimal(p.x_mm) + " " +
        decimal(p.y_mm) + ") (property \"Reference\" \"" + ref + "\" (at 0 0) (layer \"" +
        side[0] + ".SilkS\") (hide yes)) (attr smd exclude_from_pos_files exclude_from_bom)\n"
        "  (pad \"1\" smd circle (at 0 0) (size " + d + " " + d + ") (layers \"" + side + "\" \"" +
        side[0] + ".Mask\") (property pad_prop_testpoint) (net " + quote_kicad_string(site.net) + ")))\n");
    return text;
}

// Keep the Item 610 fixture selection. Also reject a target in a rule area
// or a second part's courtyard, even if the part has a smaller Fab outline.
void check_envelopes(TestAccessReport& access, const PlacementBoard& placement) {
    access.no_access.clear();
    for (auto& [net, row] : access.nets) {
        std::erase_if(row.targets, [&](const ProbeTarget& t) {
            const double radius = t.diameter_um / 2;
            for (const auto& area : placement.keepouts) {
                if (area.bbox_um.inflated(radius).contains(t.position_um)) {
                    row.in_keepout.push_back(t);
                    return true;
                }
            }
            for (const auto& part : placement.parts) {
                if (t.kind == ProbeKind::TestPad && t.id.starts_with(part.reference + ".")) continue;
                const auto& yard = t.side == "F.Cu" ? part.front_courtyard : part.back_courtyard;
                if (!yard.empty() && yard.bbox_um.inflated(radius).contains(t.position_um)) {
                    row.shadowed.push_back(t);
                    return true;
                }
            }
            return false;
        });
        if (!row.do_not_probe && row.targets.empty()) access.no_access.push_back(net);
    }
}

bool selected(const TestAccessReport& access, const std::string& net, const std::string& id) {
    auto row = access.nets.find(net);
    return row != access.nets.end() &&
           std::ranges::any_of(row->second.targets, [&](const auto& t) { return t.id == id; });
}
} // namespace

FixtureAudit audit_fixture(const ZoneRefillInput& source, const Board& b, const TestAccessOptions& options,
                           const ZoneRefillRunner& runner) {
    FixtureAudit out;
    try {
        auto pcb = read_kicad_pcb(source.board);
        const auto& fixture = options.profile;
        const auto placement = extract_placement_board(pcb);
        auto inspect = [&](const KiCadPcb& copy) {
            auto result = audit_test_access(copy, fixture, options.do_not_probe, options.heights);
            check_envelopes(result, placement);
            return result;
        };
        out.access = inspect(pcb);
        for (const auto& [name, net] : b.nets)
            if (net.kind != Kind::other && (!out.access.nets.contains(name) ||
                out.access.nets.at(name).targets.empty())) out.uncovered.push_back(name);
        if (!out.access.missing_body_outline.empty())
            throw std::invalid_argument("Supply the missing body outlines.");
        auto l = layout_for(pcb, placement, fixture);
        Board inventory;
        for (const auto& t : l.copper) inventory.nets.try_emplace(t.net);
        if (!geometry(inventory, l)) throw std::invalid_argument("Check the fixture geometry.");
        std::vector<Probe> probes;
        auto reserve = [&](Point p, double diameter) {
            for (auto side : {"F.Cu", "B.Cu"}) probes.push_back({p.x_mm, p.y_mm, side, diameter});
        };
        for (const auto& [net, row] : out.access.nets)
            for (const auto& t : row.targets) reserve(mm(t.position_um), t.diameter_um / 1000);
        unsigned serial = 1;
        std::map<std::string, Proposal> pending;
        for (const auto& name : out.uncovered) {
            if (name.empty() || options.do_not_probe.contains(name)) continue;
            std::string ref;
            do { ref = "TP" + std::to_string(serial++); } while (pcb.find_footprint(ref));
            std::vector<Proposal> sites;
            for (const auto& t : l.copper) {
                if (t.net != name || (fixture.side != "Both" && t.layer != fixture.side)) continue;
                for (int i = 0; i <= 32; ++i) {
                    auto sample = [i](double a, double z) {
                        return std::round(std::lerp(a, z, i / 32.) * 1e6) / 1e6;
                    };
                    Landing site{name, t.layer, {sample(t.start.x_mm, t.end.x_mm),
                                                 sample(t.start.y_mm, t.end.y_mm)}};
                    double gap = margin(l, site, probes);
                    if (gap >= 0) sites.push_back({site, l.diameter_mm, gap});
                }
            }
            std::stable_sort(sites.begin(), sites.end(), [](const auto& a, const auto& z) {
                return a.margin_mm > z.margin_mm;
            });
            // Check the new target with the same cone, height, grid and pitch rules.
            for (std::size_t i = 0; i < std::min<std::size_t>(sites.size(), 32); ++i) {
                const auto& pad = sites[i];
                auto trial = read_kicad_pcb(add_pad(pcb, pad, ref));
                if (!selected(inspect(trial), name, ref + ".1")) continue;
                pcb = std::move(trial);
                pending.emplace(ref, pad);
                reserve(pad.site.centre, pad.diameter_mm);
                break;
            }
        }
        if (!pending.empty()) {
            auto final_access = inspect(pcb);
            for (const auto& [ref, pad] : pending)
                if (!selected(final_access, pad.site.net, ref + ".1"))
                    throw std::invalid_argument("Check the complete set of new probes.");
            for (const auto& [net, row] : out.access.nets)
                if (!row.targets.empty() && final_access.nets.at(net).targets.empty())
                    throw std::invalid_argument("Keep access to the original nets.");
            const auto result = check_saved_board({pcb.raw_text, source.project, source.rules}, runner);
            if (!result.violations.empty() || !result.opens.empty())
                throw std::invalid_argument("KiCad found a violation or an open connection.");
            out.preview = pcb.raw_text;
            out.proposals = std::move(pending);
        }
    } catch (const std::exception& error) {
        out.refusal = error.what();
    }
    return out;
}

} // namespace kr::bringup
