// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/serdes_com.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>

namespace {
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using kr::SerdesChannel;
using kr::SerdesSettings;
using kr::IbisAmiEngine;
using kr::ComAnalyzer;
using Complex = std::complex<double>;
const std::vector<kr::SerdesPair> four{{1,2},{3,4}}, eight{{1,2},{3,4},{5,6},{7,8}};

// Write full matrices, including the row breaks found in real .sNp files.
template<class Matrix>
std::string sweep(Matrix matrix, unsigned n = 4, unsigned bins = 64, bool dc = true,
                  std::string format = "RI") {
    std::ostringstream data;
    data.imbue(std::locale::classic());
    data << std::setprecision(17) << "! fixture\n# GHz S " << format << " R 50\n";
    for (unsigned f = dc ? 0 : 1; f <= bins; ++f) {
        data << f;
        std::vector<Complex> s(n*n);
        matrix(s, std::polar(1., -std::numbers::pi*f/bins));
        for (unsigned i = 0; i < n*n; ++i) {
            if (format == "RI") data << ' ' << s[i].real() << ' ' << s[i].imag();
            else {
                double mag = std::abs(s[i]);
                if (format == "DB") mag = 20*std::log10(std::max(1e-15, mag));
                data << ' ' << mag << ' ' << std::arg(s[i])*180/std::numbers::pi;
            }
            if (i%n == n-1) data << " ! row\n";
        }
    }
    return data.str();
}

std::string line(double gain = 1, int delay = 3, double echo = 0, unsigned bins = 64,
                 bool dc = true, const std::string& format = "RI") {
    return sweep([=](auto& s, Complex z) {
        s[8] = s[13] = s[2] = s[7] = std::pow(z,delay)*(gain+echo*std::pow(z,8));
    }, 4, bins, dc, format);
}

SerdesChannel coupled(double near, double far) {
    return SerdesChannel::read(sweep([=](auto& s, Complex z) {
        s[16] = s[25] = 0.5*z;
        s[22] = s[31] = near*z;
        s[20] = s[29] = far*z;
    }, 8), eight);
}

SerdesSettings quiet() {
    SerdesSettings s;
    s.samples_per_ui = 8;
    s.symbols = 508;
    s.pattern = kr::SerdesPattern::prbs7;
    s.rx_noise_rms_v = 0;
    s.tx_snr_db = 400;
    return s;
}

std::string model(std::string specific = "") {
    return R"((Reference | ignore this ( line
      (Description "reference | test")
      (Reserved_Parameters
        (AMI_Version (Usage Info) (Type String) (Value "7.2"))
        (GetWave_Exists (Usage Info) (Type Boolean) (Value False))
        (Init_Returns_Impulse (Usage Info) (Type Boolean) (Value True)))
      (Model_Specific )" + specific + "))";
}

void same_eyes(const kr::SerdesResult& r) {
    REQUIRE(r.statistical.height_v > 0);
    CHECK(r.measured.height_v == Approx(r.statistical.height_v).epsilon(0.02));
    CHECK(r.measured.width_ui == Approx(r.statistical.width_ui).epsilon(0.02));
}
}  // namespace

TEST_CASE("SerDes reconstructs delayed matched channels on two transform grids", "[serdes]") {
    for (const auto& format : {"RI","MA","DB"}) {
        const auto c = SerdesChannel::read(line(0.5,4,0,60,false,format), four);
        CHECK(c.extrapolated_dc());
        CHECK(c.sample_interval_s() == Approx(1./120e9));
        CHECK(c.negative_energy_fraction() < 1e-20);
        CHECK(c.frequencies()[10].insertion_loss_db == Approx(6.02059991328));
        CHECK(c.frequencies()[10].return_loss_db > 250);
        CHECK(std::abs(c.frequencies()[10].ild_db) < 1e-9);
        CHECK_FALSE(c.frequencies()[10].icr_db);
        const auto pulse = c.single_bit_response(8);
        for (unsigned i = 0; i < pulse.size(); ++i)
            CHECK(pulse[i] == Approx(i >= 4 && i < 12 ? 0.5 : 0.).margin(1e-12));
    }
    const auto c = SerdesChannel::read(line(), four);
    CHECK_FALSE(c.extrapolated_dc());
    CHECK(c.impulse().size() == 128);
    CHECK(c.impulse()[3] == Approx(1));
    CHECK_THROWS(c.single_bit_response(0));
    auto near_dc = line(0.5,0);
    near_dc.replace(near_dc.find("\n0 ")+1, 1, "1e-9");
    CHECK(SerdesChannel::read(near_dc,four).extrapolated_dc());
}

TEST_CASE("SerDes verifies every port and coherent passivity before extracting the victim", "[serdes]") {
    const auto coherent = sweep([](auto& s, Complex) { s[0] = s[1] = 0.8; });
    CHECK_THROWS_WITH(SerdesChannel::read(coherent, four), ContainsSubstring("non-passive"));
    CHECK_THROWS_WITH(SerdesChannel::read(line(1.1),four), ContainsSubstring("non-passive"));
    CHECK_THROWS_WITH(SerdesChannel::read(line(0.5,-2),four), ContainsSubstring("acausal"));
    const auto bad = sweep([](auto& s, Complex z) {
        s[16] = s[25] = 0.5;
        s[63] = 0.1*std::conj(z);
    },8);
    CHECK_THROWS_WITH(SerdesChannel::read(bad, eight), ContainsSubstring("acausal"));
    CHECK_THROWS(SerdesChannel::read(bad,four));
    CHECK_THROWS(SerdesChannel::read(line(), {{1,2},{2,4}}));
    CHECK_THROWS(SerdesChannel::read(line(), {{1,2}}));
    CHECK_THROWS(SerdesChannel::read(line(),four,1));
    CHECK_THROWS(SerdesChannel::read("0 1 2",four));
    CHECK_THROWS(SerdesChannel::read("# Hz Z MA R 50",four));
    CHECK_THROWS(SerdesChannel::read("# GHz S MA R 50\n0 -1 0",four));
    CHECK_THROWS(SerdesChannel::read("# Hz S RI R 50\n0 0 0",four));
    CHECK_THROWS(SerdesChannel::read("# Hz S RI R 50\nNaN",four));
    auto broken = line();
    broken.replace(broken.find("\n1 ")+1,1,"1.1");
    CHECK_THROWS_WITH(SerdesChannel::read(broken,four), ContainsSubstring("uniform"));
}

TEST_CASE("SerDes mixed modes retain independent NEXT and FEXT paths", "[serdes]") {
    auto c = coupled(0.04,0.03);
    const auto& f = c.frequencies()[0];
    REQUIRE(f.next.size() == 1);
    REQUIRE(f.fext.size() == 1);
    CHECK(f.next[0].real() == Approx(0.04));
    CHECK(f.fext[0].real() == Approx(0.03));
    REQUIRE(f.icr_db);
    CHECK(*f.icr_db == Approx(20));
    auto asymmetric = SerdesChannel::read(sweep([](auto& s, Complex) {
        s[0] = s[5] = -0.1;
        s[8] = 0.7;
        s[13] = 0.3;
    }), four);
    const auto& p = asymmetric.frequencies()[0];
    CHECK(p.sdd21.real() == Approx(0.5));
    CHECK(p.scd21.real() == Approx(0.2));
    CHECK(p.sdd11.real() == Approx(-0.1));
}

TEST_CASE("SerDes AMI parser checks version, domains, shape and isolation policy", "[serdes]") {
    const auto input = model(R"((TX_FFE
        (Tap_1 (Usage In) (Type Float) (Range -0.2 -0.4 0))
        (Tap_0 (Usage In) (Type Float) (List 0.8 1) (Default 1)))
        (RX_DFE (Tap_0 (Usage InOut) (Type Float) (Value +0.3)))
        (CTLE_Zero_Hz (Usage In) (Type Float) (Value 1e9))
        (CTLE_Pole_Hz (Usage In) (Type Float) (Value 2e9)))");
    const auto root = IbisAmiEngine::parse(input);
    CHECK(root.head() == "Reference");
    CHECK(root.find("Description")->atom_at(1) == "reference | test");
    auto s = quiet();
    s.ami = input;
    const auto r = ComAnalyzer::analyze(SerdesChannel::read(line(0.6),four),s);
    CHECK(r.eye.dfe_v.size() == 1);
    CHECK(r.json.find("\"ctle_pole_hz\":2000000000") != std::string::npos);
    for (const auto& text : {"", "(", "(Empty)", "(A \"unterminated)", "(A) (B)",
                             "(((((((((((((((((((", "(X (Reserved_Parameters (AMI_Version))))"})
        CHECK_THROWS(IbisAmiEngine::parse(text));
    for (const auto& body : {"(DLL foo.so)", "(Executable path)", "(TX_FFE)(TX_FFE)",
                             "(TX_FFE (Tap_1))", "(RX_DFE (Tap_0 (Usage In)(Type Float)(Value -1)))",
                             "(CTLE_Pole_Hz (Usage In)(Type Float)(Value NaN))",
                             "(CTLE_Pole_Hz (Usage In)(Type Float)(List 1 2)(Default 3))",
                             "(CTLE_Pole_Hz (Usage In)(Type Float)(Range 3 0 1))",
                             "(CTLE_Pole_Hz (Usage In)(Type Float)(Value 0)(Default 1))"})
        CHECK_THROWS(IbisAmiEngine::parse(model(body)));
    auto wrong = model();
    wrong.replace(wrong.find("7.2"),3,"5.1");
    CHECK_THROWS(IbisAmiEngine::parse(wrong));
    wrong = model();
    wrong.replace(wrong.find("False"),5,"True");
    CHECK_THROWS(IbisAmiEngine::parse(wrong));
}

TEST_CASE("SerDes Init gives identical one-tap samples at two rates", "[serdes]") {
    const auto channel = SerdesChannel::read(line(),four);
    for (unsigned m : {8,16}) {
        auto s = quiet();
        s.samples_per_ui = m;
        s.ami = model("(TX_FFE (Tap_0 (Usage In)(Type Float)(Value 0.8)))");
        const auto a = IbisAmiEngine::simulate(channel,s);
        CHECK(a.ui_s == Approx(m/128e9));
        CHECK(a.phase == m/2);
        CHECK(a.clock_s.front() == Approx((3+m*0.5)/128e9));
        CHECK(a.statistical.height_v == Approx(0.64));
        CHECK(a.statistical.width_ui == 1);
        CHECK(a.waveform_v[0] == Approx(0.32));
        CHECK(a.waveform_v[7*m] == Approx(-0.32));
        CHECK(a.waveform_v[127*m] == Approx(0.32));
        same_eyes(a);
        s.isolated_init = true;
#ifdef __linux__
        const auto b = IbisAmiEngine::simulate(channel,s);
        CHECK(a.waveform_v == b.waveform_v);
        CHECK(a.clock_s == b.clock_s);
#else
        CHECK_THROWS(IbisAmiEngine::simulate(channel,s));
#endif
    }
}

TEST_CASE("SerDes FFE and bounded decision feedback cancel a delayed echo", "[serdes]") {
    const auto c = SerdesChannel::read(line(0.6,2,0.25),four);
    CHECK(c.impulse()[10] == Approx(0.25));
    CHECK(std::abs(c.frequencies()[8].ild_db) > 0.1);
    auto s = quiet();
    const auto raw = IbisAmiEngine::simulate(c,s);
    CHECK(raw.statistical.height_v == Approx(0.28));
    CHECK(raw.peak_isi_v == Approx(0.1));
    same_eyes(raw);
    s.ffe = {0.75,-0.3125};
    const auto ffe = IbisAmiEngine::simulate(c,s);
    CHECK(ffe.statistical.height_v > raw.statistical.height_v);
    same_eyes(ffe);
    s.ffe = {1};
    s.dfe_limits = {0.25};
    const auto clipped = IbisAmiEngine::simulate(c,s);
    CHECK(clipped.dfe_v.front() == Approx(0.06));
    CHECK(clipped.statistical.height_v == Approx(0.4));
    same_eyes(clipped);
    s.dfe_limits = {0.5};
    const auto dfe = IbisAmiEngine::simulate(c,s);
    CHECK(dfe.statistical.height_v == Approx(0.48));
    same_eyes(dfe);
    s.modulation = kr::SerdesModulation::pam4;
    s.pattern = kr::SerdesPattern::prbs15;
    s.symbols = 32767;
    const auto pam = IbisAmiEngine::simulate(c,s);
    CHECK(pam.bits == 65534);
    CHECK(pam.errors == 0);
    CHECK(pam.statistical.height_v == Approx(0.16));
    same_eyes(pam);
}

TEST_CASE("SerDes sampled CTLE inverts the exponential response of a dispersive line", "[serdes]") {
    // The sampled shelf is (2-z^-1*1.5)/(1-z^-1*0.5). Its inverse gives
    // the geometric tail. A second echo still needs one feedback tap.
    const auto c = SerdesChannel::read(sweep([](auto& s, Complex z) {
        s[8] = s[13] = (0.6 + 0.1*std::pow(z,8))*(1.-0.5*z)/(2.-1.5*z);
    },4,128),four);
    auto s = quiet();
    s.dfe_limits = {0.2};
    const auto raw = IbisAmiEngine::simulate(c,s);
    s.ctle_pole_hz = -std::log(0.5)/(2*std::numbers::pi*c.sample_interval_s());
    s.ctle_zero_hz = s.ctle_pole_hz/2;
    const auto eq = IbisAmiEngine::simulate(c,s);
    CHECK(eq.statistical.height_v > raw.statistical.height_v);
    CHECK(eq.statistical.height_v == Approx(0.48));
    CHECK(eq.dfe_v.front() == Approx(0.04));
    same_eyes(eq);
}

TEST_CASE("SerDes COM uses the one-sided Gaussian detector quantile", "[serdes]") {
    auto s = quiet();
    s.rx_noise_rms_v = 0.01;
    const auto good = ComAnalyzer::analyze(SerdesChannel::read(line(0.8),four),s);
    const auto weak = ComAnalyzer::analyze(SerdesChannel::read(line(0.1),four),s);
    CHECK(good.signal_v == Approx(0.32));
    CHECK(good.interference_v == Approx(0.0426489079392));
    CHECK(good.com_db == Approx(20*std::log10(0.32/0.0426489079392)));
    CHECK(good.com_db-weak.com_db == Approx(20*std::log10(8.)));
    CHECK(good.pass);
    CHECK_FALSE(weak.pass);
    CHECK(weak.eye.statistical.ber[4] == Approx(0.5*std::erfc(4/std::sqrt(2.))));
    s.detector_error_ratio = 1e-16;
    const auto rare = ComAnalyzer::analyze(SerdesChannel::read(line(0.8),four),s);
    CHECK(rare.interference_v == Approx(0.0822208221613));
    CHECK(rare.com_db < good.com_db);
    REQUIRE(rare.eye.zero_error_upper_95);
    CHECK(*rare.eye.zero_error_upper_95 == Approx(1-std::pow(0.05,1./508)));
}

TEST_CASE("SerDes COM convolves aggressors, increases with equalization and closes with crosstalk", "[serdes]") {
    auto s = quiet();
    s.rx_noise_rms_v = 0.003;
    const auto clean = ComAnalyzer::analyze(coupled(0,0),s);
    const auto near = ComAnalyzer::analyze(coupled(0.1,0),s);
    const auto both = ComAnalyzer::analyze(coupled(0.1,0.35),s);
    CHECK(clean.com_db > near.com_db);
    CHECK(near.com_db > both.com_db);
    CHECK(near.pass);
    CHECK_FALSE(both.pass);
    CHECK(near.interference_v == Approx(0.04+0.003*4.10747965459));
    const auto echo = SerdesChannel::read(line(0.55,2,0.4),four);
    const auto before = ComAnalyzer::analyze(echo,s);
    s.dfe_limits = {1};
    const auto after = ComAnalyzer::analyze(echo,s);
    CHECK_FALSE(before.pass);
    CHECK(after.pass);
    CHECK(after.com_db > before.com_db);
}

TEST_CASE("SerDes jitter changes the bathtub and reports measured errors separately", "[serdes]") {
    const auto channel = SerdesChannel::read(line(),four);
    auto s = quiet();
    s.rj_rms_ui = 0.02;
    s.dj_pp_ui = 0.25;
    s.dcd_pp_ui = 0.125;
    s.rx_noise_rms_v = 0.005;
    s.mask_half_height_v = 0.35;
    const auto recovered = ComAnalyzer::analyze(channel,s);
    const auto& eye = recovered.eye;
    CHECK(eye.errors == 0);
    CHECK(eye.statistical.ber.front() > eye.statistical.ber[eye.phase]);
    CHECK(eye.statistical.width_ui < 1);
    CHECK(eye.measured.ber.front() > 0);
    s.phase = (eye.phase + s.samples_per_ui/2)%s.samples_per_ui;
    const auto shifted = ComAnalyzer::analyze(channel,s);
    CHECK(shifted.eye.mask_hits > 0);
    CHECK(shifted.eye.errors > 0);
    CHECK_FALSE(shifted.eye.zero_error_upper_95);
    CHECK(shifted.eye.statistical.height_v == 0);
    CHECK_FALSE(shifted.pass);
    CHECK(shifted.eye.jitter_rms_v > 0);
    CHECK(shifted.json.find("\"zero_error_upper_95\":null") != std::string::npos);
}

TEST_CASE("SerDes deterministic reports retain the effective settings and provenance", "[serdes]") {
    const auto channel = SerdesChannel::read(line(0.7),four);
    SerdesSettings s;
    const auto a = ComAnalyzer::analyze(channel,s);
    const auto b = ComAnalyzer::analyze(channel,s);
    CHECK(a.json == b.json);
    CHECK(a.eye.waveform_v == b.eye.waveform_v);
    CHECK(a.eye.svg() == b.eye.svg());
    CHECK(a.eye.svg().ends_with("</svg>"));
    CHECK(a.eye.svg().find("nan") == std::string::npos);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(a.json).parse(root,error));
    CHECK(root.obj_val.at("provenance").str_val == "reference-model");
    CHECK(root.obj_val.at("warning").str_val.find("extrapolated") != std::string::npos);
    CHECK(root.obj_val.at("parameters").obj_val.at("samples_per_ui").int_val == 16);
    CHECK(root.obj_val.at("statistical").obj_val.at("ber").arr_val.size() == 16);
    CHECK(root.obj_val.at("com").obj_val.at("db").num_val == a.com_db);
    CHECK(root.obj_val.at("channel").obj_val.at("sha256").str_val.size() == 64);
}

TEST_CASE("SerDes refuses invalid rate, input, feedback and distribution parameters", "[serdes]") {
    const auto c = SerdesChannel::read(line(),four);
    auto invalid = [&](auto change) {
        auto s = quiet();
        change(s);
        CHECK_THROWS(IbisAmiEngine::simulate(c,s));
    };
    invalid([](auto& s) { s.phase = 8; });
    invalid([](auto& s) { s.symbols = 0; });
    invalid([](auto& s) { s.ffe.clear(); });
    invalid([](auto& s) { s.ffe = {1,3}; });
    invalid([](auto& s) { s.dfe_limits = {-1}; });
    invalid([](auto& s) { s.ctle_zero_hz = 1; });
    invalid([](auto& s) { s.detector_error_ratio = 0; });
    invalid([](auto& s) { s.rj_rms_ui = -0.1; });
    invalid([](auto& s) { s.tx_peak_v = NAN; });
    invalid([](auto& s) { s.mask_half_height_v = -1; });
}

TEST_CASE("SerDes combines qualified coupling files and extrapolates low bins", "[serdes]") {
    auto data = line(0.5,8);
    const auto body = data.find("\n0 ");
    data.erase(body, data.find("\n5 ")-body);
    auto c = SerdesChannel::read(data,four);
    CHECK(c.extrapolated_dc());
    CHECK(c.impulse()[8] == Approx(0.5));
    const auto far = SerdesChannel::read(line(0.03),four);
    const auto near = SerdesChannel::read(line(0.04),four);
    c.add_aggressor(far, kr::CrosstalkEnd::far_end);
    c.add_aggressor(near, kr::CrosstalkEnd::near_end);
    CHECK(*c.frequencies().front().icr_db == Approx(20));
    auto s = quiet();
    s.rx_noise_rms_v = 0.001;
    s.next_peak_v = 0.6;
    const auto r = ComAnalyzer::analyze(c,s);
    CHECK(r.json.find("FEXT") != std::string::npos);
    CHECK(r.json.find("NEXT") != std::string::npos);
    CHECK(r.com_db == Approx(ComAnalyzer::analyze(coupled(0.04,0.03),s).com_db));
    CHECK_THROWS(c.add_aggressor(c,kr::CrosstalkEnd::far_end));
    CHECK_THROWS(c.add_aggressor(SerdesChannel::read(line(0.1,1,0,60),four),kr::CrosstalkEnd::near_end));
}

TEST_CASE("SerDes reference front end integrates receiver noise independently of TX loss", "[serdes]") {
    auto s = quiet();
    const auto c = SerdesChannel::read(line(0.7,16),four);
    s.noise_density_v2_per_ghz = 1e-6;
    const auto white = ComAnalyzer::analyze(c,s);
    CHECK(white.eye.noise_rms_v == Approx(0.008));
    s.baud = 16e9;
    s.samples_per_ui = 16;
    s.tx_rise_s = 12e-12;
    s.rx_bandwidth_hz = 12e9;
    s.ctle_dc_db = -6;
    s.ctle_zero_hz = 2e9;
    s.ctle_pole_hz = 4e9;
    s.ctle_second_pole_hz = 16e9;
    s.dfe_limits.assign(4,0.5);
    const auto filtered = ComAnalyzer::analyze(c,s);
    CHECK(filtered.eye.ui_s == Approx(1./16e9));
    CHECK(filtered.eye.noise_rms_v < white.eye.noise_rms_v);
    CHECK(filtered.eye.noise_rms_v > 0);
    s.tx_rise_s = 6e-12;
    const auto faster = ComAnalyzer::analyze(c,s);
    CHECK(faster.eye.noise_rms_v == Approx(filtered.eye.noise_rms_v));
    CHECK(faster.eye.pulse_v != filtered.eye.pulse_v);
    s.baud = 1e9;
    CHECK_THROWS(ComAnalyzer::analyze(c,s));
}

TEST_CASE("SerDes long-record waveform agrees with direct cyclic PRBS convolution", "[serdes]") {
    auto s = quiet();
    s.ffe.assign(32,0.01);
    s.ffe[0] = 0.65;
    s.ctle_pole_hz = 0.3e9;
    s.ctle_zero_hz = 0.2e9;
    const auto c = SerdesChannel::read(line(0.8),four);
    const auto direct = IbisAmiEngine::simulate(c,s);
    s.symbols = 32767;
    const auto fast = IbisAmiEngine::simulate(c,s);
    CHECK(fast.waveform_v.size() == 32767*8);
    for (std::size_t k = 0; k < direct.waveform_v.size(); k += 79)
        CHECK(fast.waveform_v[k] == Approx(direct.waveform_v[k]).margin(1e-11));
}

// Optional offline replay of the September 2013 IEEE 802.3bj public data.
// Run in the directory containing the six extracted .s4p files. The draft
// study used a package sweep. Here the reference planes are the file ports.
TEST_CASE("SerDes public channel decisions at fixed equalization", "[.][serdes-reference]") {
    if (!std::ifstream("Beth_shortReflective_THRU.s4p")) SKIP("Requires the IEEE 802.3bj channel archive");
    auto read = [](const std::string& name) {
        std::ifstream file(name+".s4p",std::ios::binary);
        REQUIRE(file.good());
        std::ostringstream text;
        text << file.rdbuf();
        return SerdesChannel::read(text.str(),{{1,3},{2,4}},0.1);
    };
    SerdesSettings s;
    s.samples_per_ui = 32;
    s.symbols = 254;
    s.baud = 25.78125e9;
    s.tx_rise_s = 8e-12;
    s.rx_bandwidth_hz = 0.75*s.baud;
    s.noise_density_v2_per_ghz = 5.2e-8;
    s.rx_noise_rms_v = 0;
    s.tx_snr_db = 29;
    s.next_peak_v = 0.6;
    s.dfe_limits.assign(14,1);
    s.rj_rms_ui = 0.01;
    s.dj_pp_ui = 0.1;
    s.ctle_dc_db = -8;
    s.ctle_pole_hz = s.baud/4;
    s.ctle_zero_hz = s.ctle_pole_hz*std::pow(10.,s.ctle_dc_db/20);
    s.ctle_second_pole_hz = s.baud;
    s.ffe = {-0.1,0.78,-0.12};
    s.main_tap = 1;
    for (bool short_line : {true,false}) {
        const std::string prefix = short_line ? "Beth_shortReflective_" : "Beth_longSmooth_";
        auto c = read(prefix+"THRU");
        c.add_aggressor(read(prefix+"NEXT"),kr::CrosstalkEnd::near_end);
        c.add_aggressor(read(prefix+"FEXT"),kr::CrosstalkEnd::far_end);
        CHECK(c.frequencies()[1289].insertion_loss_db ==
              Approx(short_line ? 10.472 : 31.768).margin(0.001));
        const auto r = ComAnalyzer::analyze(c,s);
        CAPTURE(r.com_db);
        CHECK(r.pass == short_line);
        // Published cases D and E, slide 9. Compare the screening difference
        // explicitly, without claiming package-model equivalence.
        CHECK(r.com_db == Approx(short_line ? 3.5858 : 2.1693).margin(0.5));
    }
}

TEST_CASE("SerDes equalizer search compares normalized taps and breaks ties by input order", "[serdes]") {
    const auto channel = SerdesChannel::read(sweep([](auto& s, Complex z) {
        s[8] = s[13] = 0.6 + 0.24*std::pow(z,8) + 0.096*std::pow(z,16);
    }),four);
    auto s = quiet();
    s.rx_noise_rms_v = 0.002;
    const auto before = ComAnalyzer::analyze(channel,s);
    kr::SerdesEqualizer candidate;
    candidate.ffe = {1./1.4,-0.4/1.4};
    const auto best = ComAnalyzer::optimize(channel,s,{{},candidate,candidate});
    REQUIRE(best.chosen_equalizer);
    CHECK(*best.chosen_equalizer == 1);
    CHECK(best.com_db > before.com_db);
    CHECK(best.eye.statistical.height_v > before.eye.statistical.height_v);
    CHECK(best.eye.measured.height_v > before.eye.measured.height_v);
    kr::detail::JsonValue report;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(best.json).parse(report,error));
    CHECK(report.obj_val.at("trials").arr_val.size() == 3);
    CHECK(report.obj_val.at("trials").arr_val[1].obj_val.at("com_db").num_val == best.com_db);
    CHECK_THROWS(ComAnalyzer::optimize(channel,s,{}));
    s.ami = model();
    CHECK_THROWS(ComAnalyzer::optimize(channel,s,{candidate}));
}

TEST_CASE("SerDes PAM4 bounds and BER include all Gray decision boundaries", "[serdes]") {
    const auto c = SerdesChannel::read(line(),four);
    auto s = quiet();
    s.symbols = 32767;
    s.pattern = kr::SerdesPattern::prbs15;
    s.modulation = kr::SerdesModulation::pam4;
    s.rx_noise_rms_v = 0.18;
    const auto r = IbisAmiEngine::simulate(c,s);
    const auto p = r.phase;
    REQUIRE(r.statistical.lower_v[p].size() == 4);
    CHECK(r.statistical.lower_v[p][0] == Approx(-0.4));
    CHECK(r.statistical.upper_v[p][2] == Approx(0.4/3));
    // Independent closed form for equiprobable Gray PAM4 with additive noise.
    auto q = [&](double x) { return 0.5*std::erfc(x*0.4/(3*s.rx_noise_rms_v*std::sqrt(2.))); };
    CHECK(r.statistical.ber[p] == Approx(0.75*q(1)+0.5*q(3)-0.25*q(5)));
    CHECK(r.measured.ber[p] == Approx(r.statistical.ber[p]).margin(0.006));
    s.rj_rms_ui = 0.15;
    const auto jittered = IbisAmiEngine::simulate(c,s);
    CHECK(jittered.statistical.ber[p] > r.statistical.ber[p]);
    CHECK(jittered.statistical.ber.front() > jittered.statistical.ber[p]);
}

namespace {

std::vector<kr::DataTransition> downspread() {
    std::vector<kr::DataTransition> edges;
    double t = 0;
    // Use two periods of the 33 kHz sweep. Omit every fifth crossing.
    for (std::size_t i = 0; t < 2. / 33000; ++i) {
        if (i % 5 != 4) edges.push_back({i, t});
        const double triangle = 2 * std::abs(std::remainder(t * 33000, 1.));
        t += 1 / (5e9 * (1 - .005 * triangle));
    }
    return edges;
}

}  // namespace

TEST_CASE("A 4.9 MHz tracking clock keeps the 5 Gb/s downspread eye open", "[serdes][replay807]") {
    const auto edges = downspread();
    const kr::RecoveryConfig s{kr::RecoveryLoop::GoldenPllV1, 5e9, 4.9e6, .006, 2e-6, 6};
    const auto r = IbisAmiEngine::replay_clock(s, edges).value();
    CHECK(r.evidence == "finite-record timing");
    CHECK(r.eye.config.loop == kr::RecoveryLoop::GoldenPllV1);
    CHECK(r.eye.config.bandwidth_hz == 4.9e6);
    CHECK(r.eye.config.acquisition_s == 2e-6);
    CHECK(r.eye.excluded > 0);
    CHECK(r.eye.phase_error_s.size() + r.eye.excluded + 1 == edges.size());
    CHECK(r.gaps > 0);
    CHECK(r.eye.longest_gap_ui == 2);
    CHECK(r.eye.fixed_pp_ui == Approx(95).margin(1));
    CHECK(r.eye.fixed_eye_ui == 0);
    CHECK(r.nominal_eye_ui == 0);
    CHECK(r.nominal_pp_ui > 700);
    CHECK(r.eye.locked);
    CHECK(r.eye.cycle_slips == 0);
    CHECK(r.minimum_slips == 0);
    CHECK(r.eye.tracking_eye_ui > .98);
    CHECK(r.eye.tracking_pp_s <= 2e-12);
    CHECK(r.peak_error_s <= 2e-12);
    const auto repeat = IbisAmiEngine::replay_clock(s, edges).value();
    const bool identical = r.eye.phase_error_s == repeat.eye.phase_error_s;
    CHECK(identical);
}

TEST_CASE("A clock holds its rate across missing transitions", "[serdes][replay807]") {
    kr::RecoveryConfig s{kr::RecoveryLoop::GoldenPllV1, 10e9, 5e6, .001, 500e-9, 80};
    std::vector<kr::DataTransition> edges;
    for (unsigned i = 0; i < 12000; ++i)
        if (i < 9000 || i >= 9066)
            edges.push_back({i, i / (s.bit_rate_hz * 1.0006)});
    const auto tracking = IbisAmiEngine::replay_clock(s, edges).value();
    CHECK(tracking.gaps == 1);
    CHECK(tracking.eye.longest_gap_ui == 67);
    CHECK(tracking.eye.locked);
    CHECK(tracking.peak_error_s < 0.01e-12);
    CHECK(tracking.nominal_eye_ui == 0);
    CHECK(tracking.eye.fixed_eye_ui == Approx(1));
    s.loop = kr::RecoveryLoop::FirstOrderV1;
    const auto first = IbisAmiEngine::replay_clock(s, edges).value();
    CHECK(first.eye.locked);
    CHECK(first.peak_error_s > 15e-12);
    CHECK(first.eye.tracking_eye_ui < tracking.eye.tracking_eye_ui);

    // A 100 ppm correction cannot remove 600 ppm of drift.
    s.capture_fraction = .0001;
    const auto lost = IbisAmiEngine::replay_clock(s, edges).value();
    CHECK_FALSE(lost.eye.locked);
    CHECK(lost.minimum_slips == 6);
    CHECK(lost.eye.tracking_eye_ui == 0);
}

TEST_CASE("Clock replay counts slips and rejects invalid records", "[serdes][replay807]") {
    const kr::RecoveryConfig s{kr::RecoveryLoop::FirstOrderV1, 1e9, 1e7, .001, 0, 2};
    kr::DataTransition edges[] = {{3, 0}, {4, 1e-9}, {5, 6e-9}};
    const auto r = IbisAmiEngine::replay_clock(s, edges).value();
    CHECK_FALSE(r.eye.locked);
    CHECK(r.eye.cycle_slips == 4);
    CHECK(r.minimum_slips == 4);
    CHECK(r.peak_error_s == Approx(4e-9));
    CHECK_FALSE(IbisAmiEngine::replay_clock(s, {}));
    edges[2].time_s = 1e7;
    CHECK_FALSE(IbisAmiEngine::replay_clock(s, edges));
    edges[2].time_s = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(IbisAmiEngine::replay_clock(s, edges));
}
