// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/package_3d.hpp"
#include "scene_export.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using XYZ = std::array<double,3>;

std::uint32_t read32(const std::string& bytes, std::size_t pos) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= std::uint32_t(static_cast<unsigned char>(bytes.at(pos+i))) << (8*i);
    return value;
}

struct Bounds {
    XYZ low{1e6,1e6,1e6}, high{-1e6,-1e6,-1e6};
    void add(XYZ point) {
        for (int i = 0; i < 3; ++i) {
            low[i] = std::min(low[i],point[i]);
            high[i] = std::max(high[i],point[i]);
        }
    }
};

void check_bounds(const Bounds& box, const GeneratedFootprint& fp) {
    const auto& s = fp.spec;
    const auto x = std::max({s.body_x_nm.nominal_nm, s.lead_span_x_nm.nominal_nm, s.body_diameter_nm,
                             s.family == PackageFamily::ThtAxial ? s.lead_spacing_nm + s.lead_diameter_nm : 0});
    const auto y = std::max({s.body_y_nm.nominal_nm, s.lead_span_y_nm.nominal_nm, s.body_diameter_nm});
    const XYZ size{double(x)/kNmPerMm, double(y)/kNmPerMm, double(s.body_height_nm)/kNmPerMm};
    for (int i = 0; i < 3; ++i) {
        const double minimum = i == 2 ? 0 : -size[i]/2;
        CHECK(std::abs(box.low[i] - minimum) < .01);
        CHECK(std::abs(box.high[i] - minimum - size[i]) < .01);
    }
    CHECK(box.low[0]*kNmPerMm >= fp.metrics.courtyard_min_x_nm);
    CHECK(box.high[0]*kNmPerMm <= fp.metrics.courtyard_max_x_nm);
    CHECK(-box.high[1]*kNmPerMm >= fp.metrics.courtyard_min_y_nm);
    CHECK(-box.low[1]*kNmPerMm <= fp.metrics.courtyard_max_y_nm);
}

void check_package(const GeneratedFootprint& fp) {
    const auto model = generate_package_3d(fp);
    const auto repeat = generate_package_3d(fp);
    CHECK(model.step == repeat.step);
    CHECK(model.glb == repeat.glb);
    CHECK(model.step.starts_with("ISO-10303-21;"));
    CHECK(model.step.ends_with("END-ISO-10303-21;\n"));
    CHECK(model.step.find("MANIFOLD_SOLID_BREP") != std::string::npos);
    Bounds step;
    std::istringstream records(model.step);
    std::string line;
    const std::string tag = "CARTESIAN_POINT('',(";
    while (std::getline(records,line)) {
        const auto start = line.find(tag);
        if (start == std::string::npos) continue;
        std::istringstream coords(line.substr(start + tag.size()));
        coords.imbue(std::locale::classic());
        XYZ p{};
        char comma;
        if (!(coords >> p[0] >> comma >> p[1] >> comma >> p[2])) FAIL("Invalid STEP point");
        step.add(p);
    }
    check_bounds(step,fp);

    detail::SceneSource source;
    source.package = true;
    std::ostringstream log;
    auto scene = detail::filter_scene(model.glb,source,0,log);
    CHECK(scene.find(R"("package":true)") != std::string::npos);
    CHECK(log.str().empty());
    const std::size_t length = read32(model.glb,12);
    REQUIRE(scene.ends_with(std::string_view(model.glb).substr(20+length)));
    detail::JsonValue doc;
    std::string error;
    REQUIRE(detail::StrictJsonParser(std::string_view(model.glb).substr(20,length)).parse(doc,error));
    const auto& views = doc.obj_val.at("bufferViews").arr_val;
    const auto& primitives = doc.obj_val.at("meshes").arr_val.at(0).obj_val.at("primitives").arr_val;
    Bounds glb;
    std::vector<XYZ> contacts;
    for (const auto& prim : primitives) {
        const auto id = prim.obj_val.at("attributes").obj_val.at("POSITION").int_val;
        const auto& accessor = doc.obj_val.at("accessors").arr_val.at(id).obj_val;
        const auto& view = views.at(accessor.at("bufferView").int_val).obj_val;
        const auto offset = 28 + length + view.at("byteOffset").int_val;
        Bounds part;
        for (long long i = 0; i < accessor.at("count").int_val; ++i) {
            const auto coord = [&](int k) {
                return 1000.0*std::bit_cast<float>(read32(model.glb,offset + 12*i + 4*k));
            };
            const XYZ p{coord(0), -coord(2), coord(1)};
            part.add(p);
            glb.add(p);
            if (prim.obj_val.at("material").int_val == 1 && p[2] == 0) contacts.push_back(p);
        }
        if (prim.obj_val.at("material").int_val == 2) {
            const auto& pin = fp.pads.front();
            CHECK((part.low[0]+part.high[0])*pin.x_nm >= 0);
            CHECK((part.low[1]+part.high[1])*pin.y_nm <= 0);
        }
    }
    check_bounds(glb,fp);
    for (const auto& pad : fp.pads) {
        if (pad.is_paste_window) continue;
        CAPTURE(pad.number);
        // A BGA land can be smaller than the ball. Use the contact face.
        const auto on_pad = [&](XYZ p) {
            return std::abs(p[0]*kNmPerMm-pad.x_nm) <= pad.width_nm/2 + 10000 &&
                   std::abs(-p[1]*kNmPerMm-pad.y_nm) <= pad.height_nm/2 + 10000;
        };
        CHECK(std::any_of(contacts.begin(),contacts.end(),on_pad));
    }
}
}  // namespace

TEST_CASE("Package solids and meshes agree with all footprint presets", "[package_3d]") {
    for (const auto& name : kr::list_footprint_presets()) {
        CAPTURE(name);
        kr::FootprintSpec s;
        REQUIRE(kr::lookup_footprint_preset(name,s));
        check_package(kr::generate_footprint(s));
    }
}

TEST_CASE("Package dimensions use the custom specification", "[package_3d]") {
    kr::FootprintSpec s;
    std::string error;
    REQUIRE(kr::parse_footprint_spec_json(
        R"({"preset":"LQFP-32","body_y_mm":8,"lead_span_y_mm":10,"body_height_mm":1.87})",s,error));
    check_package(kr::generate_footprint(s));
    s.body_height_nm = 0;
    CHECK_THROWS_AS(kr::generate_package_3d(kr::generate_footprint(s)), std::invalid_argument);
    REQUIRE(kr::lookup_footprint_preset("BGA-64",s));
    s.body_height_nm = s.ball_diameter_nm;
    CHECK_THROWS_AS(kr::generate_package_3d(kr::generate_footprint(s)), std::invalid_argument);
}
