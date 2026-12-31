// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_flex_curved.hpp"
#include "kr/em3d_waveport.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>

namespace {
using namespace kr::layered;
using namespace kr::waveport;
namespace flex = kr::curved;

void add(Assembly &a, const std::vector<Solid> &solids) {
    a.solids.insert(a.solids.end(), solids.begin(), solids.end());
}
double volume(const Mesh &m, const Tet &t) {
    auto v = [&](int j, int k) { return double(m.nodes[t.nodes[j]][k] - m.nodes[t.nodes[0]][k]); };
    double d = 0;
    for (int i = 0; i < 3; ++i) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        d += v(1, i) * (v(2, j) * v(3, k) - v(2, k) * v(3, j));
    }
    return d / 6;
}
TEST_CASE("Eight copper layers, four via pairs and sixteen plane clearances", "[927]") {
    Assembly a{{{0, 0, 0}, {2400000, 1200000, 900000}}, 1, {}, {}};
    auto board = rectangle(0, 0, 2400000, 1200000);
    for (int layer = 0; layer < 8; ++layer) {
        Nm z = layer * 100000;
        a.solids.push_back({board, z, z + 100000, 2, 0, 0});
        if (layer == 2 || layer == 5)
            a.solids.push_back({board, z, z + 20000, 3, 20 + layer, 1});
    }
    for (int pair = 0; pair < 4; ++pair)
        for (int side = 0; side < 2; ++side) {
            int net = 1 + 2 * pair + side;
            Nm x = 300000 + 600000 * pair, y = 300000 + 600000 * side;
            for (int l = 0; l < 8; ++l) {
                Nm z = 100000 * l;
                if (l == 2 || l == 5)
                    a.solids.push_back({octagon({x, y}, 165000), z, z + 20000, 2, 0, 2, true});
                else
                    a.solids.push_back({octagon({x, y}, 110000), z, z + 20000, 3, net, 2});
            }
            a.solids.push_back({rectangle(x, y - 20000, x + 240000, y + 20000), 700000, 720000, 3, net, 2});
            add(a, barrel({x, y}, 45000, 25000, 0, 720000, 3, 1, net, 3));
            add(a, ball({x + 195000, y, 770000}, 50000, 4, 4, net, 5));
        }
    auto m = assemble(a, 4);
    CHECK(m.antipads == 16);
    CHECK(m.interfaces > 0);
    std::set<int> nets;
    double sum = 0, minimum = 1e30;
    for (auto &t : m.elements) {
        double v = volume(m, t);
        sum += v;
        minimum = std::min(minimum, v);
        if (t.net)
            nets.insert(t.net);
    }
    CHECK(minimum > 0);
    CHECK(std::abs(sum / (2400000. * 1200000 * 900000) - 1) < 1e-11);
    CHECK(nets.size() == 10);
    CHECK(m.json() == assemble(a, 1).json());
}

TEST_CASE("Four free-standing loop launches join both landings", "[927]") {
    Assembly a{{{0, 0, 0}, {1200000, 1000000, 400000}}, 1, {}, {}};
    for (int i = 0; i < 4; ++i) {
        Nm y = 120000 + i * 230000;
        for (Nm x : {100000, 1100000})
            a.solids.push_back(
                {rectangle(x - 50000, y - 50000, x + 50000, y + 50000), 0, 40000, 2, i + 1, 1});
        add(a, bondwire({{100000, y, 60000}, {450000, y, 300000}, {750000, y, 300000}, {1100000, y, 60000}},
                        20000, 3, i + 1, 2));
    }
    auto m = assemble(a);
    CHECK(m.interfaces > 0);
    CHECK(m.msh().find("$EndElements") != std::string::npos);
    a.solids.erase(a.solids.begin() + 2);
    CHECK_THROWS_AS(assemble(a), std::invalid_argument);
}

// Solve the transverse electrostatic FEM problem on the input triangles
// of one uniform connector. Eliminate free nodes to recover C per metre,
// then use the lossless TEM solution for both complex scattering terms.
std::array<Complex, 2> coax(const Mesh &mesh, int pin) {
    std::map<int, int> net;
    std::map<int, int> index;
    std::vector<std::array<int, 3>> triangles;
    Nm x0 = pin == 1 ? 0 : 3000000;
    for (auto &t : mesh.elements) {
        if (t.net)
            for (int n : t.nodes)
                net[n] = t.net;
        if (t.material != 3)
            continue;
        std::array<int, 3> triangle{};
        int count = 0;
        for (int n : t.nodes) {
            auto [x, y, z] = mesh.nodes[n];
            if (z == 0 && x > x0 && x < x0 + 3000000)
                triangle.at(count++) = n;
        }
        if (count == 3) {
            triangles.push_back(triangle);
            for (int n : triangle)
                index.try_emplace(n, int(index.size()));
        }
    }
    int size = int(index.size());
    REQUIRE(size > 2);
    std::vector<std::vector<double>> k(size, std::vector<double>(size));
    for (auto t : triangles) {
        XY d[3];
        for (int i = 0; i < 3; ++i) {
            auto a = mesh.nodes[t[(i + 1) % 3]], b = mesh.nodes[t[(i + 2) % 3]];
            d[i] = {a[0] - b[0], a[1] - b[1]};
        }
        double area = std::abs(double(d[0][0]) * d[1][1] - double(d[1][0]) * d[0][1]);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                k[index.at(t[i])][index.at(t[j])] +=
                    (double(d[i][0]) * d[j][0] + double(d[i][1]) * d[j][1]) / (2 * area);
    }
    // Schur complement at the PEC boundaries. The centre pin is at one
    // volt, its surrounding shield at zero.
    for (auto [id, i] : index)
        if (!net[id]) {
            REQUIRE(k[i][i] > 0);
            for (int j = 0; j < size; ++j)
                if (j != i && k[j][i] != 0) {
                    double f = k[j][i] / k[i][i];
                    for (int h = 0; h < size; ++h)
                        k[j][h] -= f * k[i][h];
                }
        }
    double charge = 0;
    for (auto [a, i] : index)
        if (net[a] == pin)
            for (auto [b, j] : index)
                if (net[b] == pin)
                    charge += k[i][j];
    REQUIRE(charge > 0);
    double z = 376.730313668 / (std::sqrt(2.1) * charge);
    REQUIRE(z > 35);
    REQUIRE(z < 60);
    double phase = 2 * std::numbers::pi * 10e9 * std::sqrt(2.1) * .004 / 299792458.;
    Complex denom(2 * std::cos(phase), (z / 50 + 50 / z) * std::sin(phase));
    return {Complex(0, (z / 50 - 50 / z) * std::sin(phase)) / denom, 2. / denom};
}

TEST_CASE("Two SMA envelopes reuse a labelled mesh and agree with monolithic geometry", "[927]") {
    Assembly a{{{0, 0, 0}, {6000000, 3000000, 4000000}}, 1, {}, {}};
    auto body = rectangle(-1500000, -1500000, 1500000, 1500000);
    Instance sma{{{-1500000, -1500000, 0}, {1500000, 1500000, 4000000}},
                 {1500000, 1500000, 0},
                 {{body, 0, 4000000, 1, 0, 0},
                  {octagon({}, 1300000), 0, 4000000, 2, 2, 1},
                  {octagon({}, 1000000), 0, 4000000, 3, 0, 2},
                  {octagon({}, 300000), 0, 4000000, 2, 1, 3}}};
    // Concentric refinement inside the dielectric.
    for (Nm r = 400000; r < 1000000; r += 100000)
        sma.solids.push_back({octagon({}, r), 0, 4000000, 3, 0, 2});
    a.instances.push_back(sma);
    sma.translation[0] += 3000000;
    sma.net_offset = 2;
    a.instances.push_back(sma);
    auto mesh = assemble(a);
    CHECK(mesh.hits == 1);
    REQUIRE(mesh.instance_keys.size() == 2);
    CHECK(mesh.instance_keys[0].size() == 64);
    CHECK(mesh.instance_keys[0] == mesh.instance_keys[1]);
    CHECK(mesh.msh() == assemble(a, 4).msh());
    Assembly mono{a.bounds, a.background, {}, {}};
    for (auto &inst : a.instances)
        for (auto s : inst.solids) {
            for (auto &q : s.outline)
                for (int k = 0; k < 2; ++k)
                    q[k] += inst.translation[k];
            if (s.net)
                s.net += inst.net_offset;
            mono.solids.push_back(s);
        }
    auto ref = assemble(mono);
    CHECK(kr::input_sha256(mesh.json()) == kr::input_sha256(ref.json()));
    for (int pin : {1, 3}) {
        auto actual = coax(mesh, pin), reference = coax(ref, pin);
        CHECK(std::abs(actual[0] - reference[0]) <= .01);
        CHECK(std::abs(actual[1] - reference[1]) <= .01);
        CHECK(std::abs(std::norm(actual[0]) + std::norm(actual[1]) - 1) < 1e-12);
    }
    for (auto &part : a.instances[1].solids)
        if (part.material == 3)
            part.material = 7;
    CHECK(assemble(a).hits == 0);
    a.instances[1].translation = a.instances[0].translation;
    CHECK_THROWS_WITH(assemble(a), "conflicting same-priority overlapping materials or nets");
}
TEST_CASE("Invalid overlaps, opens, shorts and lost antipads fail closed", "[927]") {
    Solid s{rectangle(0, 0, 10, 10), 0, 10, 1, 1, 2};
    Assembly a{{{0, 0, 0}, {30, 25, 10}}, 2, {s}, {}};
    a.solids.push_back({rectangle(10, 0, 20, 10), 0, 10, 1, 2, 2});
    CHECK_THROWS_WITH(assemble(a), "conductor short");
    a.solids.back().net = 1;
    a.solids.back().outline = rectangle(15, 0, 20, 10);
    CHECK_THROWS_WITH(assemble(a), "conductor open");
    a.solids.back() = {s.outline, 0, 10, 3, 0, 1, true};
    CHECK_THROWS_WITH(assemble(a), "dropped antipad");
    a.solids.back() = {s.outline, 0, 10, 3, 0, 3};
    CHECK_THROWS_WITH(assemble(a), "missing conductor");
    a.solids.push_back({s.outline, 0, 10, 4, 0, 2});
    CHECK_THROWS_WITH(assemble(a), "conflicting same-priority overlapping materials or nets");
    a.solids.pop_back();
    a.solids.back().outline = {{0, 0}, {17, 15}, {0, 15}};
    CHECK_THROWS_WITH(assemble(a), "off-lattice planar subdivision");
    a.solids.back().outline = {{0, 0}, {10, 10}, {10, 0}, {0, 10}};
    CHECK_THROWS_AS(assemble(a), std::invalid_argument);
    CHECK_THROWS_AS(barrel({}, 1, 0, 0, 1, 2, 3, 1, 4), std::invalid_argument);
    CHECK_THROWS_AS(ball({}, 1, 0, 1, 1, 2), std::invalid_argument);
    CHECK_THROWS_AS(bondwire({{0, 0, 0}, {1, 1, 1}}, 2, 1, 1, 1), std::invalid_argument);
}

Aperture port() {
    return {{{0, 0, 0}, {1000000, 22860000, 10160000}},
            {1000000, 11430000, 5080000},
            0,
            22860000,
            10160000,
            2000000,
            1000000,
            7,
            2,
            3};
}
TEST_CASE("One-sided aperture winding, Palace attributes and truncation", "[929]") {
    auto p = port();
    auto f = clip(p, 2, 250000, 8);
    REQUIRE(f.triangles.size() == 128);
    CHECK(f.nodes.size() == 81);
    auto window = p;
    window.width = 12000000;
    window.height = 6000000;
    auto boundary = clip(window).patch;
    Assembly model{p.cutout, 1, {}, {}, {boundary}};
    auto volume_mesh = assemble(model);
    CHECK(std::count(volume_mesh.boundary_attributes.begin(), volume_mesh.boundary_attributes.end(), 7) == 2);
    CHECK(volume_mesh.msh().find(" 2 2 7 7 ") != std::string::npos);
    CHECK(volume_mesh.json().find("\"boundary\"") != std::string::npos);
    model.patches.push_back(boundary);
    CHECK_THROWS_WITH(assemble(model), "overlapping boundary patches");
    model.patches = {{{{10000, 10000, 0}, {900000, 500000, 0}}, 9}};
    CHECK_NOTHROW(assemble(model));
    model.patches[0].box.low[2] = 1;
    CHECK_THROWS_AS(assemble(model), std::invalid_argument);
    auto automatic = p;
    automatic.width = automatic.height = 0;
    CHECK(clip(automatic, 2, 250000, 8).nodes == f.nodes);
    CHECK(solve(automatic, Section::rectangular_te, 1e10, 1).cutoff_hz ==
          solve(p, Section::rectangular_te, 1e10, 1).cutoff_hz);
    CHECK(f.wave_ports.find("\"Mode\":2,\"Offset\":0.25,\"PolarityAttributes\":[2,3]") != std::string::npos);
    CHECK(f.boundary_mode.find("BoundaryMode") != std::string::npos);
    p.center[0] = 0;
    auto reverse = clip(p, 1, 0, 8);
    CHECK(reverse.triangles[0][1] == f.triangles[0][2]);
    p.center[0] = 1000;
    CHECK_THROWS_AS(clip(p), std::invalid_argument);
    p = port();
    p.center[2]--;
    CHECK_THROWS_AS(solve(p, Section::microstrip, 1e9, 4), std::invalid_argument);
    p = port();
    p.width = 5 * p.trace_width;
    p.height = 5 * p.substrate_height;
    CHECK_NOTHROW(clip(p));
    p.height--;
    CHECK_THROWS_AS(clip(p), std::invalid_argument);
    p = port();
    p.width = 5 * p.trace_width - 1;
    CHECK_THROWS_AS(clip(p), std::invalid_argument);
}
TEST_CASE("Analytic TE modes and independent quasi-static textbook impedances", "[929]") {
    auto p = port();
    for (int m : {1, 2}) {
        double f = 10e9 * m;
        auto mode = solve(p, Section::rectangular_te, f, 1, m);
        CHECK(std::abs(mode.cutoff_hz / (6.55714e9 * m) - 1) < .005);
        CHECK(std::abs(mode.gamma_per_m.imag() / (158.24 * m) - 1) < .005);
        CHECK(std::abs(mode.impedance_ohm.real() / 499. - 1) < .005);
        REQUIRE(mode.hz_field.size() == 289);
        CHECK(std::abs(mode.hz_field[16] - (m == 1 ? -1 : 1)) < 1e-12);
        CHECK(solve(p, Section::rectangular_te, 5e9, 1, m).gamma_per_m.real() > 0);
        CHECK_THROWS_AS(solve(p, Section::rectangular_te, mode.cutoff_hz, 1, m), std::invalid_argument);
    }
    for (double f : {1e8, 1e9}) {
        auto micro = solve(p, Section::microstrip, f, 4);
        // Wheeler wide-strip approximation with the usual (1+12h/w) filling factor.
        double ee = 2.5 + 1.5 / std::sqrt(7.);
        double z = 120 * std::numbers::pi / (std::sqrt(ee) * (2 + 1.393 + .667 * std::log(3.444)));
        CHECK(std::abs(micro.impedance_ohm.real() / z - 1) < .01);
        CHECK(std::abs(micro.effective_eps / ee - 1) < .01);
        auto strip = solve(p, Section::stripline, f, 4);
        CHECK(std::abs(strip.impedance_ohm.real() / 32.67 - 1) < .01);
        CHECK(strip.effective_eps == 4);
        REQUIRE(strip.potential.size() == 33 * 33);
        CHECK(strip.potential[16 * 33 + 16] == 1);
        CHECK(strip.potential[8 * 33 + 16] == 0);
        CHECK(strip.potential[12 * 33 + 16] > 0);
        CHECK(std::abs(strip.potential[12 * 33 + 16] - strip.potential[20 * 33 + 16]) < 1e-8);
        CHECK(micro.potential[24 * 33 + 16] > 0);
        CHECK(micro.face.nodes[16 * 33 + 8][1] == p.center[1] - p.trace_width / 2);
    }
    CHECK_THROWS_AS(solve(p, Section::rectangular_te, 1e9, 1, 0, 0), std::invalid_argument);
    CHECK_THROWS_AS(solve(p, Section::microstrip, 1e9, 1, 2), std::invalid_argument);
}

TEST_CASE("Lossy reference planes, lumped feed removal and correlated power", "[929]") {
    for (double f : {1e9, 2e9, 7e9}) {
        Fixture a{{1.25, 2 * std::numbers::pi * f / 2e8}, .02, {}, {}}, b{{2., f / 1e7}, .01, {}, {}};
        Complex s = std::polar(.95, .3);
        auto measured = s * std::exp(-a.gamma_per_m * a.length_m - b.gamma_per_m * b.length_m);
        auto through = deembed({{0., measured}, {measured, 0.}}, 50, {a, b});
        CHECK(std::abs(through[0][1] - s) < 1e-12);
        a.series_ohm = {2, 3};
        a.shunt_siemens = {.001, .003};
        Complex z = {45, 10};
        auto load = a.series_ohm + 1. / (1. / z + a.shunt_siemens);
        auto reflection = (load - 50.) / (load + 50.) * std::exp(-2. * a.gamma_per_m * a.length_m);
        CHECK(std::abs(deembed({{reflection}}, 50, {a})[0][0] - (z - 50.) / (z + 50.)) < 1e-12);
    }
    CHECK_FALSE(passive({{.6, .6}, {.6, .6}}));
    CHECK_THROWS_WITH(deembed({{.9}}, 50, {{{1., 0.}, 1., {}, {}}}),
                      "passivity failed after power-wave transformation");
    CHECK_THROWS_WITH(deembed({{0.}}, 50, {{{20., 0.}, 1., {}, {}}}), "ill-conditioned fixture");
    CHECK_THROWS_WITH(deembed({{0.}}, 50, {{{}, 0., 100., {}}}), "singular power-wave transformation");
    CHECK_THROWS_AS(deembed({{1.01}}, 50, {{}}), std::invalid_argument);
}

TEST_CASE("Kurokawa conjugation and unitary driven transformations", "[929]") {
    References r(3, 50), z{{45, 18}, {60, -8}, {42, 7}};
    Matrix s{{.1, Complex(.2, -.3), .05}, {.35, -.1, .17}, {.15, .12, .2}};
    auto changed = renormalize(s, r, z);
    CHECK(passive(changed));
    auto back = renormalize(changed, z, r);
    double q = std::sqrt(.5);
    Matrix u{{q, q, 0.}, {q, -q, 0.}, {0., 0., Complex(0., 1.)}};
    auto terminal = convert(s, u, Basis::terminal);
    auto modal = convert(terminal, u, Basis::modal);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            CHECK(std::abs(back[i][j] - s[i][j]) <= 1e-12);
            CHECK(std::abs(modal[i][j] - s[i][j]) <= 1e-9);
        }
    Complex load{60, -15}, ref{70, 12};
    auto gamma = renormalize({{(load - 50.) / (load + 50.)}}, {50.}, {ref});
    CHECK(std::abs(gamma[0][0] - (load - std::conj(ref)) / (load + ref)) < 1e-12);
    Matrix even_odd{{.2, 0.}, {0., .8}}, pairs{{q, q}, {q, -q}};
    auto t = convert(even_odd, pairs, Basis::terminal);
    // Common and differential voltages have unequal natural references.
    Matrix voltage{{1., .5}, {1., -.5}};
    auto physical = convert(even_odd, voltage, Basis::terminal, {25., 100.}, {50., 50.});
    CHECK(std::abs(physical[0][1] - t[0][1]) < 1e-12);
    auto restored = convert(physical, voltage, Basis::modal, {25., 100.}, {50., 50.});
    CHECK(std::abs(restored[1][1] - .8) < 1e-12);
    CHECK(std::abs(restored[0][1]) < 1e-12);
    CHECK(std::abs(t[0][0] - .5) < 1e-9);
    CHECK(std::abs(t[1][0] + .3) < 1e-9);
    CHECK_THROWS_AS(convert(even_odd, even_odd, Basis::modal), std::invalid_argument);
    CHECK_THROWS_AS(renormalize(s, r, {50., 0., 50.}), std::invalid_argument);
    CHECK_THROWS_AS(renormalize(s, r, {50.}), std::invalid_argument);
    CHECK_THROWS_AS(passive({{1., 1.}}), std::invalid_argument);
    CHECK_THROWS_AS(passive({}), std::invalid_argument);
    auto files = write({{1e9, t}, {2e9, t}}, 50, Basis::terminal);
    CHECK(files.extension == ".s2p");
    CHECK(files.touchstone.find("Driven Terminal") != std::string::npos);
    CHECK(files.json.find("Driven Terminal") != std::string::npos);
    auto modes = write({{1e9, s}}, 50, Basis::modal);
    CHECK(modes.json.find("Driven Modal") != std::string::npos);
    CHECK(modes.touchstone.find("Driven Modal") != std::string::npos);
    CHECK(write({{1., {{.125, .25}, {.5, .625}}}}, 50, Basis::modal)
              .touchstone.find("1 0.125 0 0.5 0 0.25 0 0.625 0") != std::string::npos);
    CHECK_THROWS_AS(write({{2., s}, {1., s}}, 50, Basis::modal), std::invalid_argument);
}

flex::Cutout flex_board(double angle) {
    kr::FoldBend bend{"flex", "left", "right", {3, 0}, {0, 1}, 1, angle};
    return {10000000,
            2000000,
            100000,
            {0, 0},
            {0, 1},
            {flex::from_fold(bend, 100000)},
            {{{{0, 0, 0}, {10000000, 2000000, 10000}},
              1,
              1,
              {{{3500000, 500000, 0}, {3600000, 600000, 10000}},
               {{3800000, 500000, 0}, {3900000, 600000, 10000}}}},
             {{{0, 0, 10000}, {10000000, 2000000, 90000}}, 2, 0, {}},
             {{{0, 900000, 90000}, {10000000, 1100000, 100000}}, 1, 2, {}}}};
}
TEST_CASE("Conformal quadratic flex plies, arc lengths, exit frames and coupling", "[937]") {
    auto flat = flex_board(0);
    auto f = flex::estimate(flat, 1000000, 4);
    CHECK(f.flat_ohm == f.bent_ohm);
    CHECK(f.arm_capacitance_f == 0);
    CHECK(flex::mesh(flat).exit_tangent.x == 1);
    double prior = 0;
    for (double angle : {90., 180.}) {
        auto c = flex_board(angle);
        auto m = flex::mesh(c);
        REQUIRE(m.neutral_arcs_nm.size() == 1);
        double theta = angle * std::numbers::pi / 180;
        CHECK(std::abs(m.neutral_arcs_nm[0] - 1e6 * theta) < 1e-8);
        CHECK(std::abs(m.exit_tangent.x - std::cos(theta)) < 1e-12);
        CHECK(std::abs(m.exit_tangent.z + std::sin(theta)) < 1e-12);
        CHECK(std::abs(m.exit_normal.x * m.exit_tangent.x + m.exit_normal.z * m.exit_tangent.z) < 1e-12);
        CHECK(m.json().find("\"hex27\"") != std::string::npos);
        CHECK(m.diagnostics.empty());
        std::size_t curved = 0;
        double maximum = 0;
        for (auto &e : m.elements) {
            auto a = m.nodes_nm[e.nodes[0]], b = m.nodes_nm[e.nodes[1]], d = m.nodes_nm[e.nodes[2]];
            if (std::abs(a.z + d.z - 2 * b.z) > 1e-3) {
                ++curved;
                auto radius = [](auto v) { return std::hypot(v.x - 3e6, v.z + 950000); };
                maximum = std::max(maximum, std::abs(radius(a) - radius(b)));
            }
        }
        CHECK(curved > 0);
        CHECK(maximum < 1e-7);
        auto est = flex::estimate(c, 1000000, 4);
        CHECK(est.bent_ohm - est.flat_ohm > prior);
        prior = est.bent_ohm - est.flat_ohm;
        if (angle == 180) {
            CHECK(std::abs(est.arm_capacitance_f / 1.398e-14 - 1) < .001);
            CHECK(est.coupling_fraction > 0);
        } else
            CHECK(est.arm_capacitance_f == 0);
        c.remove_voids_up_to_nm = 100000;
        auto filled = flex::mesh(c);
        CHECK(filled.diagnostics.size() == 2);
        CHECK(filled.json().find("defeatured void") != std::string::npos);
        CHECK(filled.elements.size() < m.elements.size());
    }
}
TEST_CASE("Compression is reported and impossible bends or openings are refused", "[937]") {
    auto c = flex_board(-90);
    c.bends[0].radius_nm = 60000;
    auto tight = flex::mesh(c);
    REQUIRE(tight.diagnostics.size() == 1);
    CHECK(tight.diagnostics[0].find("compression") != std::string::npos);
    CHECK(tight.exit_tangent.z > 0.999);
    c.bends[0].radius_nm = 50000;
    CHECK_THROWS_AS(flex::mesh(c), std::invalid_argument);
    c = flex_board(180);
    c.bends.push_back(c.bends.front());
    CHECK_THROWS_WITH(flex::mesh(c), "overlapping or out-of-bounds bend");
    c.bends[1].bend_line.x = 6500000;
    CHECK_THROWS_WITH(flex::mesh(c), "fold arms intersect or lack certified clearance");
    c.bends[1].angle_deg = -90;
    CHECK_NOTHROW(flex::mesh(c));
    c = flex_board(181);
    CHECK_THROWS_AS(flex::mesh(c), std::invalid_argument);
    c = flex_board(90);
    c.plies.push_back(c.plies.back());
    CHECK_THROWS_AS(flex::mesh(c), std::invalid_argument);
    c.plies.front().voids[0].low[0] = -1;
    CHECK_THROWS_AS(flex::mesh(c), std::invalid_argument);
    c.axis = {};
    CHECK_THROWS_AS(flex::mesh(c), std::invalid_argument);
}
} // namespace
