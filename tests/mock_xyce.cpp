// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Independent closed-form solutions for the four small Item 637 circuits.
#include <cmath>
#include <complex>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <sstream>
#include <string>

#ifdef __linux__
#include <sys/prctl.h>
#endif

namespace {
// For a unit ramp, integrate the step response of each even/odd RLC mode.
// Series and load resistance are both 50 ohms. The rise lasts one ns.
double ramp(double time, double l, double c) {
    if (time <= 0) return 0;
    const auto a = l*c, b = l/50+50*c;
    const auto root = std::sqrt(std::complex<double>(b*b-8*a));
    const auto p = (-b+root)/(2*a), q = (-b-root)/(2*a);
    const auto integral = [=](auto s) { return (std::exp(s*time)-1.)/s; };
    return .5e9*(time-std::real((q*integral(p)-p*integral(q))/(q-p)));
}

std::string mode() {
#ifdef _WIN32
    char value[64]{};
    std::size_t n{};
    getenv_s(&n, value, sizeof(value), "KR_XYCE_FIXTURE");
    return value;
#else
    const auto* value = std::getenv("KR_XYCE_FIXTURE");
    return value ? value : "";
#endif
}
}  // namespace

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    if (argc != 4 || std::string(argv[1]) != "-l" || std::string(argv[2]) != "run.log" ||
        std::string(argv[3]) != "deck.cir" || !fs::current_path().filename().string().starts_with("kr-xyce-"))
        return 2;
#ifdef __linux__
    if (prctl(PR_GET_SECCOMP) != 2 || prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 3;
#endif
    std::ifstream input(argv[3]);
    std::ostringstream text;
    text << input.rdbuf();
    const auto deck = text.str();
    auto has = [&](const std::string& card) { return deck.find(card) != std::string::npos; };
    if (!deck.ends_with("\n.END\n") || !has("FORMAT=CSV PRECISION=17 FILE=result.csv") ||
        has(".probe") || has(".assert") || has(".control") || has("drive")) return 4;
    fs::create_directory("scratch");
    std::ofstream("scratch/extra") << "remove this too";
    std::ofstream log(argv[2]), out("result.csv");
    out << std::setprecision(17);
    const auto fault = mode();
    int count = 1;
    if (has(".OP\n.PRINT DC") && has("e5 n4 0 0 n3 100000") && has("FILE=result.csv V(N4)")) {
        out << "V(N4)\n" << -100000./100011 << '\n';
    } else if (has(".AC dec 100 1 1000000\n.PRINT AC") && has("FILE=result.csv VR(N3) VI(N3)")) {
        count = 601;
        out << "FREQ,VR(N3),VI(N3)\n";
        for (int i = 0; i < count; ++i) {
            const double hz = std::pow(10., i/100.);
            const auto v = 1./std::complex<double>(1, 2*std::numbers::pi*hz*1e-4);
            out << hz << ',' << v.real() << ',' << v.imag() << '\n';
        }
    } else if (has(".DC i2 2 0 -1\n.PRINT DC") && has("FILE=result.csv I2 V(N3)")) {
        count = 3;
        out << "Index   I2   V(N3)\n0 2 .9\n1 1 .95\n2 0 1\nEnd of Xyce(TM) Simulation\n";
    } else if (has(".TRAN ") && has(".PRINT TRAN") && has("FILE=result.csv V(N3) V(N7)") &&
               has("k4 l4 l8 0.5") && has("c7 n3 n7 ") && has("pulse(")) {
        count = 1501;
        out << "TIME,V(N3),V(N7)\n";
        for (int i = 0; i < count; ++i) {
            const auto time = i*1e-12;
            const auto response = [=](double l, double c) {
                return ramp(time-1e-10, l, c)-ramp(time-1.1e-9, l, c);
            };
            const auto even = response(1.5e-9, 1e-12), odd = response(.5e-9, 1.5e-12);
            out << time << ',' << (even+odd)/2 << ',' << (even-odd)/2 << '\n';
        }
    } else return 5;
    log << "***** This is version Xyce Release 7.10.0\n***** Solution Summary *****\n"
        << "Number Successful Steps Taken: " << count << "\nNumber Failed Steps Attempted: 2\n"
        << "Number Failed Linear Solves: 0\nNumber Nonlinear Convergence Failures: 0\n";
    if (fault == "warning") log << "Netlist warning: ignored parameter\n";
    if (fault == "extra") out << "42\n";
    out.close();
    if (fault == "truncated") std::ofstream("result.csv") << "V(N4)\n";
    if (fault == "wrong_probe") std::ofstream("result.csv") << "V(N5)\n0\n";
    if (fault == "nan") std::ofstream("result.csv") << "V(N4)\nnan\n";
    if (fault == "wrong_axis") std::ofstream("result.csv") << "I2,V(N3)\n2,.9\n.5,.95\n0,1\n";
    if (fault == "empty_field") std::ofstream("result.csv") << "I2,V(N3)\n2,\n";
    if (fault == "missing") fs::remove("result.csv");
    if (fault == "bad_log") {
        log.close();
        std::ofstream("run.log") << "***** This is version Xyce\n";
    }
    return fault == "exit" ? 7 : 0;
}
