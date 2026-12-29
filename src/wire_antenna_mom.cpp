// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/wire_antenna_mom.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

#ifndef KR_WIRE_ANTENNA_TOOL
namespace kr {
namespace {

constexpr double pi = std::numbers::pi;
using Point = std::array<double, 3>;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool positive(double x) {
    return x > 0 && std::isfinite(x);
}

std::istringstream input(std::string_view text) {
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    return in;
}

}  // namespace

std::string generate_nec2_deck(const WireAntennaModel& m) {
    require(!m.pcb_trace && m.substrate_er == 1,
            "PCB traces and dielectric substrates require full-wave FDTD/FEM (openEMS or Palace)");
    require(positive(m.frequency_hz) && positive(m.frequency_hz / 1e6), "invalid frequency");
    const double lambda = 299792458 / m.frequency_hz;
    require(positive(lambda) && positive(m.radius_m) && 2 * pi * m.radius_m / lambda <= 0.05,
            "invalid wire radius or 2*pi*radius/lambda > 0.05");
    require(m.segments > 0 && m.segments <= 2048, "invalid segment count");
    require(m.phi_count > 0 && m.phi_count <= 360 && 360 % m.phi_count == 0, "invalid azimuth count");
    require(m.load_ohm >= 0 && std::isfinite(m.load_ohm), "invalid feed resistance");
    const bool whip = m.topology == WireTopology::whip;
    const bool earth = m.ground == WireGround::sommerfeld_norton;
    const bool space = m.ground == WireGround::free_space;
    require(space || earth || m.ground == WireGround::perfect, "unknown ground model");
    require(std::isfinite(m.height_m), "invalid height");
    if (space) {
        require(m.height_m == 0, "free space uses the origin");
    } else if (whip && !earth) {
        require(m.height_m == 0, "perfect-ground whip must meet its image at z = 0");
    } else {
        require(m.height_m > m.radius_m, "height above ground must exceed wire radius");
    }
    if (earth)
        require(m.ground_er > 1 && std::isfinite(m.ground_er) && positive(m.conductivity_s_m),
                "invalid Sommerfeld-Norton soil");
    require(whip || m.segments % 2 == 1, "centre feed requires an odd segment count");
    const double length = m.length_m == 0 ? lambda / (whip ? 4 : 2) : m.length_m;
    require(positive(length), "invalid element length");

    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    // Free-format cards must still fit the solver's 132-byte line buffer.
    deck << std::setprecision(10) << "CM External wire, metres, 1 V feed\nCE\n";
    int tag = 0, count = 0;
    // The solver reverts to the standard kernel at bends and junctions.
    const bool bent = m.topology == WireTopology::helix || (whip && (space || earth));
    const double min_ratio = m.extended_kernel && !bent ? 2 : 8;
    auto wire = [&](Point a, Point b, int n) {
        count += n;
        require(count <= 2048, "exceeded 2048 segments");
        auto validate = [&](double radius) {
            const double dl = std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]) / n;
            require(dl >= 0.001 * lambda && dl <= 0.1 * lambda,
                    "segment length outside [0.001, 0.1] wavelengths");
            require(!bent || dl <= 0.05 * lambda, "bend or junction needs segments <= 0.05 wavelengths");
            require(dl / radius >= min_ratio && 2 * pi * radius / lambda <= .05, "invalid kernel radius");
            // NEC joins endpoints within 0.001 segment lengths, including
            // snapping an elevated endpoint to ground. Preserve the topology.
            if (!space && !(whip && !earth))
                require(std::min(a[2], b[2]) > std::max(radius, .001 * dl), "ground would touch the wire");
            if (m.topology == WireTopology::yagi)
                require(m.spacing_m > std::max(2 * radius, .001 * dl), "array elements would join");
        };
        validate(m.radius_m);
        std::stringstream card;
        card.imbue(std::locale::classic());
        card << std::setprecision(10) << "GW " << ++tag << ' ' << n;
        for (double v : a)
            card << ' ' << v;
        for (double v : b)
            card << ' ' << v;
        card << ' ' << m.radius_m;
        require(card.str().size() < 132, "wire card too long");
        // Check the actual card too. Formatting can collapse a small offset
        // or a gap when the coordinates are large compared with a segment.
        std::string code;
        int id, segments;
        double radius;
        require(static_cast<bool>(card >> code >> id >> segments >> a[0] >> a[1] >> a[2] >> b[0] >> b[1] >>
                                  b[2] >> radius),
                "invalid wire coordinate");
        validate(radius);
        deck << card.str() << '\n';
    };

    int feed_tag = 1, feed_segment = whip ? 1 : (m.segments + 1) / 2;
    switch (m.topology) {
    case WireTopology::dipole: {
        const double z = space ? -length / 2 : m.height_m;
        wire({0, 0, z}, {0, 0, z + length}, m.segments);
        break;
    }
    case WireTopology::whip: {
        const double z = m.height_m;
        wire({0, 0, z}, {0, 0, z + length}, m.segments);
        // The four return wires share the exact feed endpoint. A real earth
        // cannot be connected directly to the lower end of a wire.
        if (space || earth) {
            for (Point end :
                 {Point{length, 0, z}, Point{-length, 0, z}, Point{0, length, z}, Point{0, -length, z}})
                wire({0, 0, z}, end, m.segments);
        }
        break;
    }
    case WireTopology::helix: {
        require(m.length_m == 0 && m.turns > 0 && m.turns <= m.segments / 8,
                "need at least eight chords per turn");
        require(positive(m.coil_radius_m) && m.coil_radius_m > m.radius_m && positive(m.pitch_m) &&
                    m.pitch_m > 4 * m.radius_m,
                "overlapping helix turns");
        const double rise = m.pitch_m * m.turns;
        const double z = space ? -rise / 2 : m.height_m;
        auto point = [&](int i) -> Point {
            const double angle = 2 * pi * ((i * m.turns) % m.segments) / m.segments;
            return {m.coil_radius_m * std::cos(angle), m.coil_radius_m * std::sin(angle),
                    z + rise * i / m.segments};
        };
        Point last = point(0);
        for (int i = 1; i <= m.segments; ++i) {
            const Point next = point(i);
            wire(last, next, 1);
            last = next;
        }
        feed_tag = feed_segment;
        feed_segment = 1;
        break;
    }
    case WireTopology::yagi: {
        require(m.directors >= 1 && m.directors <= 64 && positive(m.spacing_m * m.directors) &&
                    m.spacing_m > 2 * m.radius_m && positive(m.reflector_m) && positive(m.director_m),
                "invalid or overlapping array elements");
        auto element = [&](double x, double size) {
            wire({x, -size / 2, m.height_m}, {x, size / 2, m.height_m}, m.segments);
        };
        element(0, length);
        element(-m.spacing_m, m.reflector_m);
        for (int i = 1; i <= m.directors; ++i)
            element(i * m.spacing_m, m.director_m);
        break;
    }
    default:
        throw std::invalid_argument("unknown wire topology");
    }

    deck << "GE " << (space ? 0 : 1) << '\n';
    if (m.extended_kernel) deck << "EK\n";
    if (earth)
        deck << "GN 2 0 0 0 " << m.ground_er << ' ' << m.conductivity_s_m << '\n';
    else if (!space)
        deck << "GN 1\n";
    if (m.load_ohm > 0)
        deck << "LD 4 " << feed_tag << ' ' << feed_segment << ' ' << feed_segment << ' ' << m.load_ohm
             << " 0\n";
    deck << "FR 0 1 0 0 " << m.frequency_hz / 1e6 << " 0\n"
         << "EX 0 " << feed_tag << ' ' << feed_segment << " 0 1 0\n"
         << "RP 0 " << (space ? 19 : 10) << ' ' << m.phi_count << " 1000 0 0 10 " << 360 / m.phi_count
         << "\nEN\n";
    return deck.str();
}

WireAntennaResult parse_nec2_output(std::string_view output, double reference_ohm) {
    require(positive(reference_ohm), "invalid reference impedance");
    WireAntennaResult result;
    enum class Table { none, feed, currents, gain };
    Table table = Table::none;
    bool efficiency = false;
    auto lines = input(output);
    for (std::string line; std::getline(lines, line);) {
        if (line.find("FREQUENCY :") != std::string::npos) {
            auto row = input(line.substr(line.find(':') + 1));
            double mhz;
            std::string units;
            require(!result.frequency_hz, "duplicate frequency");
            require((row >> mhz >> units) && units == "MHz" && positive(mhz * 1e6),
                    "expected one frequency in MHz");
            result.frequency_hz = mhz * 1e6;
        } else if (line.find("ANTENNA INPUT PARAMETERS") != std::string::npos) {
            table = Table::feed;
        } else if (line.find("CURRENTS AND LOCATION") != std::string::npos) {
            table = Table::currents;
        } else if (line.find("POWER BUDGET") != std::string::npos) {
            table = Table::none;
        } else if (line.find("EFFICIENCY") != std::string::npos) {
            auto row = input(line.substr(line.find('=') + 1));
            auto& pct = result.efficiency_percent;
            require(!efficiency && (row >> pct) && pct >= 0 && pct <= 100, "invalid efficiency");
            efficiency = true;
        } else if (line.find("RADIATION PATTERNS") != std::string::npos) {
            table = Table::gain;
        } else if (line.find("DATA CARD") != std::string::npos) {
            table = Table::none;
        } else if (table != Table::none) {
            const auto first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos ||
                std::string_view("0123456789+-.").find(line[first]) == std::string_view::npos ||
                line.compare(first, 2, "--") == 0)
                continue;
            auto row = input(line);
            int tag, segment;
            double re, im;
            if (table == Table::feed) {
                double vr, vi, ir, ii;
                require(!result.feed_segment, "duplicate feed");
                require((row >> tag >> segment >> vr >> vi >> ir >> ii >> re >> im) && tag > 0 && segment > 0 &&
                            positive(re) && std::isfinite(im),
                        "invalid or non-passive feed");
                result.feed_segment = segment;
                result.impedance_ohm = {re, im};
            } else if (table == Table::currents) {
                double x, y, z, dl;
                require((row >> segment >> tag >> x >> y >> z >> dl >> re >> im) &&
                            segment == static_cast<int>(result.currents_a.size()) + 1 && tag > 0 &&
                            std::isfinite(re) && std::isfinite(im),
                        "invalid segment current");
                result.currents_a.emplace_back(re, im);
            } else {
                WireGainSample p{};
                double vertical, horizontal, ratio, tilt, et, pt, ep, pp;
                require((row >> p.theta_deg >> p.phi_deg >> vertical >> horizontal >> p.gain_dbi >> ratio >>
                         tilt) &&
                            p.theta_deg >= 0 && p.theta_deg <= 180 && p.phi_deg >= 0 && p.phi_deg < 360 &&
                            std::isfinite(p.gain_dbi),
                        "invalid gain row");
                // The sense column is blank at a null.
                row >> std::ws;
                if (row.peek() >= 'A' && row.peek() <= 'Z') {
                    std::string sense;
                    row >> sense;
                    require(sense == "LINEAR" || sense == "RIGHT" || sense == "LEFT", "invalid polarization");
                }
                require((row >> et >> pt >> ep >> pp) && et >= 0 && ep >= 0 && std::isfinite(et + ep) &&
                            std::isfinite(pt + pp),
                        "invalid polarized fields");
                p.r_e_theta_v = std::polar(et, pt * (pi / 180));
                p.r_e_phi_v = std::polar(ep, pp * (pi / 180));
                result.pattern.push_back(p);
            }
        }
    }
    require(result.frequency_hz && efficiency && result.feed_segment &&
                result.currents_a.size() >= static_cast<std::size_t>(result.feed_segment) &&
                !result.pattern.empty(),
            "incomplete NEC-2 response");
    const auto z = result.impedance_ohm;
    result.s11 = (z - reference_ohm) / (z + reference_ohm);
    const double rho = std::abs(result.s11);
    require(rho < 1, "unresolved reflection coefficient");
    result.vswr = (1 + rho) / (1 - rho);
    return result;
}

}  // namespace kr

#else
// File adapter front end. The solver itself is never linked or loaded.
#include "rule_json.hpp"
#include <iostream>
#include <iterator>

namespace {

kr::WireAntennaModel model(std::string_view manifest, bool refine) {
    using namespace kr::rule_json;
    const auto obj =
        parse(manifest, {"schema",    "schema_version",  "topology",     "ground",       "frequency_hz",
                         "radius_m",  "height_m",        "substrate_er", "ground_er",    "conductivity_s_m",
                         "pcb_trace", "extended_kernel", "segments",     "length_m",     "coil_radius_m",
                         "pitch_m",   "turns",           "spacing_m",    "reflector_m",  "director_m",
                         "directors", "load_ohm",        "phi_count",    "reference_ohm"});
    if (text(obj, "schema") != "kr.em3d.wire_antenna")
        throw std::invalid_argument("expected kr.em3d.wire_antenna");
    kr::WireAntennaModel m;
    const auto& topology = text(obj, "topology");
    using T = kr::WireTopology;
    if (topology == "dipole")
        m.topology = T::dipole;
    else if (topology == "whip")
        m.topology = T::whip;
    else if (topology == "helix")
        m.topology = T::helix;
    else if (topology == "yagi")
        m.topology = T::yagi;
    else
        throw std::invalid_argument("unsupported topology, use full-wave FDTD/FEM for dielectric antennas");
    const auto& ground = text(obj, "ground");
    if (ground == "perfect")
        m.ground = kr::WireGround::perfect;
    else if (ground == "sommerfeld_norton")
        m.ground = kr::WireGround::sommerfeld_norton;
    else if (ground != "free_space")
        throw std::invalid_argument("unknown ground");
    auto number = [&](const char* key, double& value) {
        if (obj.obj_val.contains(key)) value = get(obj, key, Kind::Number).num_val;
    };
    auto integer = [&](const char* key, int& value) {
        if (!obj.obj_val.contains(key)) return;
        const auto& v = get(obj, key, Kind::Number);
        if (!v.is_int || v.int_val < 1 || v.int_val > 2048) throw std::invalid_argument("invalid count");
        value = static_cast<int>(v.int_val);
    };
    m.frequency_hz = get(obj, "frequency_hz", Kind::Number).num_val;
    m.radius_m = get(obj, "radius_m", Kind::Number).num_val;
    number("height_m", m.height_m);
    number("substrate_er", m.substrate_er);
    number("ground_er", m.ground_er);
    number("conductivity_s_m", m.conductivity_s_m);
    number("length_m", m.length_m);
    number("coil_radius_m", m.coil_radius_m);
    number("pitch_m", m.pitch_m);
    number("spacing_m", m.spacing_m);
    number("reflector_m", m.reflector_m);
    number("director_m", m.director_m);
    number("load_ohm", m.load_ohm);
    if (obj.obj_val.contains("pcb_trace")) m.pcb_trace = get(obj, "pcb_trace", Kind::Bool).bool_val;
    if (obj.obj_val.contains("extended_kernel"))
        m.extended_kernel = get(obj, "extended_kernel", Kind::Bool).bool_val;
    integer("segments", m.segments);
    integer("turns", m.turns);
    integer("directors", m.directors);
    integer("phi_count", m.phi_count);
    if (refine) m.segments = 2 * m.segments + (m.topology == T::whip ? 0 : 1);
    return m;
}

void write_result(const kr::WireAntennaResult& r) {
    auto pair = [](std::complex<double> v) { std::cout << '[' << v.real() << ',' << v.imag() << ']'; };
    std::cout << std::setprecision(17) << R"({"frequency_hz":)" << r.frequency_hz << R"(,"feed_segment":)"
              << r.feed_segment << R"(,"impedance_ohm":)";
    pair(r.impedance_ohm);
    std::cout << R"(,"s11":)";
    pair(r.s11);
    std::cout << R"(,"vswr":)" << r.vswr << R"(,"efficiency_percent":)" << r.efficiency_percent
              << R"(,"currents_a":[)";
    for (std::size_t i = 0; i < r.currents_a.size(); ++i) {
        if (i) std::cout << ',';
        pair(r.currents_a[i]);
    }
    std::cout << R"(],"pattern":[)";
    for (std::size_t i = 0; i < r.pattern.size(); ++i) {
        const auto& p = r.pattern[i];
        if (i) std::cout << ',';
        std::cout << R"({"theta_deg":)" << p.theta_deg << R"(,"phi_deg":)" << p.phi_deg << R"(,"gain_dbi":)"
                  << p.gain_dbi << R"(,"r_e_theta_v":)";
        pair(p.r_e_theta_v);
        std::cout << R"(,"r_e_phi_v":)";
        pair(p.r_e_phi_v);
        std::cout << '}';
    }
    std::cout << "]}\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string input{std::istreambuf_iterator<char>(std::cin), {}};
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (mode == "parse" && argc == 3) {
            std::size_t end;
            const double z0 = std::stod(argv[2], &end);
            if (argv[2][end] != '\0') throw std::invalid_argument("invalid reference impedance");
            write_result(kr::parse_nec2_output(input, z0));
        } else if (mode == "coarse" || mode == "fine")
            std::cout << kr::generate_nec2_deck(model(input, mode == "fine"));
        else
            throw std::invalid_argument("expected coarse, fine or parse reference_ohm");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 2;
    }
}
#endif
