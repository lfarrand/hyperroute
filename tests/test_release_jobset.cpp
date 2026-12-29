// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_netlist_cert.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <map>
#include <string>

TEST_CASE("Release jobset certifies the pinned pin only on the approved pad", "[release-jobset][golden]") {
    // The synthetic release has one plated pad. The oracle point is on its annular ring.
    std::ifstream input(std::string(KR_SOURCE_DIR) + "/tests/fixtures/release_jobset/test.pins");
    std::string pin;
    REQUIRE(std::getline(input, pin));
    const std::string spec = "layer F\nlayer B\npth plated\nnpth holes\n" + pin + "\n";
    const std::string pad = "%TF.CreationDate,1980-01-01T00:00:00+00:00*%\n"
                            "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n%ADD10C,2.000000*%\n"
                            "D10*\n%TO.P,R1,1*%\nX15000000Y-15000000D03*\n%TD*%\nM02*\n";
    const std::string header = "M48\n; DRILL file KiCad date 1980-01-01T00:00:00\nMETRIC\n";
    std::map<std::string, std::string> files{
        {"F", pad}, {"B", pad}, {"plated", header + "T1C1.000\n%\nT1\nX15.0Y-15.0\nM30\n"},
        {"holes", header + "%\nM30\n"}};
    using Verdict = kr::GerberNetlistCertificate::Verdict;
    const auto cert = kr::certify_gerber_netlist(spec, files);
    INFO(cert.json);
    REQUIRE(cert.verdict == Verdict::Certified);
    CHECK(kr::certify_gerber_netlist(spec, files).json == cert.json);
    files["F"].replace(pad.find("X15000000"), 9, "X12000000");
    CHECK(kr::certify_gerber_netlist(spec, files).verdict == Verdict::Failed);
    files.erase("holes");
    CHECK(kr::certify_gerber_netlist(spec, files).verdict == Verdict::Inconclusive);
}
