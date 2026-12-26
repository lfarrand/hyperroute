// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/package_3d.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

// STEP uses millimeters. The positive Y axis points up in the top view.
using Point = std::array<double, 3>;
using Face = std::vector<unsigned>;
enum Material { Body, Metal, Mark };

struct Solid {
    Material material;
    std::vector<Point> points;
    std::vector<Face> faces;
};

Point unit(Point v) {
    const double len = std::sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (!(len > 0)) throw std::invalid_argument("The package has a zero length edge or face.");
    for (auto& c : v) c /= len;
    return v;
}

Point difference(Point a, Point b) {
    return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
}

Point normal(const Solid& solid, const Face& face) {
    const auto& origin = solid.points[face[0]];
    const auto a = difference(solid.points[face[1]], origin);
    const auto b = difference(solid.points[face.back()], origin);
    return unit({a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]});
}

// Join pairs of counterclockwise rings. Each edge has two opposite uses.
Solid loft(Material material, std::vector<Point> points, unsigned sides) {
    Solid solid{material, std::move(points), {}};
    const auto end = static_cast<unsigned>(solid.points.size()) - sides;
    Face bottom, top;
    for (unsigned i = 0; i < sides; ++i) {
        bottom.push_back(sides - i - 1);
        top.push_back(end + i);
        for (unsigned j = 0; j < end; j += sides) {
            const auto a = j + i, b = j + (i + 1) % sides;
            solid.faces.push_back({a, b, b + sides, a + sides});
        }
    }
    solid.faces.push_back(std::move(bottom));
    solid.faces.push_back(std::move(top));
    return solid;
}

Solid box(Material material, double x, double y, double width, double depth, double z0, double z1) {
    if (width <= 0 || depth <= 0 || z1 <= z0)
        throw std::invalid_argument("The package dimensions do not give a positive volume.");
    const double a = x - width/2, b = x + width/2, c = y - depth/2, d = y + depth/2;
    return loft(material, {{a,c,z0},{b,c,z0},{b,d,z0},{a,d,z0},
                           {a,c,z1},{b,c,z1},{b,d,z1},{a,d,z1}}, 4);
}

// Use fixed quarter-circle samples. Include all four extrema in each ring.
Solid round_part(Material material, double x, double y, double radius, double z0, double z1,
                 bool ball = false) {
    constexpr double sine[] = {0, .0980171403, .1950903220, .2902846773, .3826834324, .4713967368,
        .5555702330, .6343932842, .7071067812, .7730104534, .8314696123, .8819212643, .9238795325,
        .9569403357, .9807852804, .9951847267, 1};
    const unsigned step = radius > 1 ? 1 : 4;
    std::vector<Point> points;
    const auto ring = [&](double z, double r) {
        for (unsigned q = 0; q < 4; ++q) {
            for (unsigned i = 0; i < 16; i += step) {
                const double a = sine[16-i]*r, b = sine[i]*r;
                const Point p[] = {{a,b,z},{-b,a,z},{-a,-b,z},{b,-a,z}};
                points.push_back({x + p[q][0], y + p[q][1], z});
            }
        }
    };
    if (ball) {
        // The two small flat faces touch the land and the substrate.
        for (int i = -4; i <= 4; ++i) {
            const int j = std::abs(i)*4;
            ring(i == -4 ? z0 : i == 4 ? z1 : z0 + radius*(1 + (i < 0 ? -sine[j] : sine[j])),
                 radius * (j == 16 ? .12 : sine[16-j]));
        }
    } else {
        ring(z0, radius);
        ring(z1, radius);
    }
    return loft(material, std::move(points), 64/step);
}

double mm(std::int64_t nm) { return static_cast<double>(nm) / kNmPerMm; }

std::vector<Solid> geometry(const GeneratedFootprint& fp) {
    using F = PackageFamily;
    const auto& s = fp.spec;
    const auto family = s.family;
    const double height = mm(s.body_height_nm);
    if (height <= 0 || fp.pads.empty())
        throw std::invalid_argument("A 3D package needs a positive body_height_mm and at least one pad.");
    const double w = mm(family == F::ThtRadial ? s.body_diameter_nm : s.body_x_nm.nominal_nm);
    const double d = mm(family == F::ThtRadial ? s.body_diameter_nm : s.body_y_nm.nominal_nm);
    const double wire = mm(s.lead_diameter_nm), ball = mm(s.ball_diameter_nm);
    const double foot = std::min(.1, height*.15);
    const double cap = std::min(.004, height*.01);
    const double base = family == F::Bga ? ball : foot;
    const double top = family == F::PinHeader ? height*.3 : height;
    std::vector<Solid> parts;
    if (family == F::ThtRadial) {
        parts.push_back(round_part(Body, 0, 0, w/2, base, top-cap));
    } else if (family == F::ThtAxial) {
        auto barrel = round_part(Body, 0, 0, d/2, -w/2, w/2);
        for (auto& p : barrel.points) p = {p[2], p[0], (p[1]/d + .5)*(height-cap)};
        parts.push_back(std::move(barrel));
    } else {
        const double core = family == F::Chip ? w - 2*mm(s.lead_length_nm.nominal_nm) : w;
        parts.push_back(box(Body, 0, 0, core, d, base, top-cap));
    }

    const auto& first = fp.pads.front();
    const double r = std::min({.28, w*.07, d*.07});
    double mx = std::clamp(mm(first.x_nm), -w/2+2*r, w/2-2*r);
    const double my = std::clamp(-mm(first.y_nm), -d/2+2*r, d/2-2*r);
    if (family == F::Chip) mx = -w/2 + mm(s.lead_length_nm.nominal_nm) + 1.5*r;
    if (family == F::PinHeader) mx -= std::min(mm(s.pitch_nm)*.3, w/2+mx-r);
    parts.push_back(round_part(Mark, mx, my, r, top-cap, top));

    for (std::size_t i = 0; i < fp.pads.size(); ++i) {
        const auto& pad = fp.pads[i];
        if (pad.is_paste_window) continue;
        const double x = mm(pad.x_nm), y = -mm(pad.y_nm);
        if (pad.is_thermal_pad) {
            parts.push_back(box(Metal, x, y, mm(pad.width_nm), mm(pad.height_nm), 0, base));
        } else if (family == F::Bga) {
            parts.push_back(round_part(Metal, x, y, ball/2, 0, ball, true));
        } else if (family == F::PinHeader) {
            const double side = wire/std::sqrt(2.);
            parts.push_back(box(Metal, x, y, side, side, 0, height));
        } else if (family == F::ThtRadial || family == F::ThtAxial) {
            const double end = family == F::ThtRadial ? base : height/2;
            parts.push_back(round_part(Metal, x, y, wire/2, 0, end));
            if (family == F::ThtAxial) {
                auto arm = round_part(Metal, 0, 0, wire/2, std::min(x, std::copysign(w/2,x)),
                                      std::max(x, std::copysign(w/2,x)));
                for (auto& p : arm.points) p = {p[2], p[0], p[1]+end};
                parts.push_back(std::move(arm));
            }
        } else {
            // Item 401 numbers the four edges left, bottom, right, top.
            const bool along_y = (family == F::Qfp || family == F::Qfn) &&
                i % static_cast<std::size_t>(s.pins_y + s.pins_x) >= static_cast<unsigned>(s.pins_y);
            const bool tab = family == F::Sot && s.pin_count == 4 && i == 3 && s.tab_width_nm.nominal_nm > 0;
            const double width = mm(tab ? s.tab_width_nm.nominal_nm : s.lead_width_nm.nominal_nm);
            const double length = mm(tab && s.tab_length_nm.nominal_nm > 0 ?
                                     s.tab_length_nm.nominal_nm : s.lead_length_nm.nominal_nm);
            const double outer = mm(along_y ? s.lead_span_y_nm.nominal_nm : s.lead_span_x_nm.nominal_nm)/2;
            const double sign = (along_y ? y : x) < 0 ? -1 : 1;
            const auto strip = [&](double a, double b, double z0, double z1) {
                const double center = sign*(a+b)/2;
                parts.push_back(along_y ? box(Metal,x,center,width,b-a,z0,z1)
                                        : box(Metal,center,y,b-a,width,z0,z1));
            };
            const double inner = outer-length;
            strip(inner, outer, 0, family == F::Chip ? height : foot);
            const double side = (along_y ? d : w)/2;
            if (outer > side && family != F::Chip && family != F::Qfn) {
                const double bend = std::max(side, inner) + std::min(foot, length/2);
                strip(std::max(side,inner), bend, foot, height/2);
                strip(side, bend, height/2, height/2+foot);
            }
        }
    }
    return parts;
}

// AP214 advanced B-rep. Each shell owns its vertices and edges.
class StepWriter {
    std::ostringstream stream;
    unsigned next = 0;

    std::string entity(const std::string& data) {
        const auto id = std::string("#") + std::to_string(++next);
        stream << id << '=' << data << ";\n";
        return id;
    }

    static std::string xyz(Point p) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::fixed << std::setprecision(12) << "('',(" << p[0] << ',' << p[1] << ',' << p[2] << "))";
        return out.str();
    }

    std::string direction(Point p) { return entity("DIRECTION" + xyz(p)); }

    std::string brep(const Solid& solid) {
        std::vector<std::string> points, vertices;
        for (auto p : solid.points) {
            points.push_back(entity("CARTESIAN_POINT" + xyz(p)));
            vertices.push_back(entity("VERTEX_POINT(''," + points.back() + ")"));
        }
        std::map<std::pair<unsigned,unsigned>, std::string> edges;
        std::string faces;
        for (const auto& face : solid.faces) {
            std::string loop;
            for (std::size_t i = 0; i < face.size(); ++i) {
                const auto a = face[i], b = face[(i+1)%face.size()];
                const auto [low, high] = std::minmax(a,b);
                auto& edge = edges[{low,high}];
                if (edge.empty()) {
                    auto dir = direction(unit(difference(solid.points[high],solid.points[low])));
                    auto vector = entity("VECTOR(''," + dir + ",1.)");
                    auto line = entity("LINE(''," + points[low] + "," + vector + ")");
                    edge = entity("EDGE_CURVE(''," + vertices[low] + "," + vertices[high] + "," + line + ",.T.)");
                }
                if (!loop.empty()) loop += ',';
                loop += entity("ORIENTED_EDGE('',*,*," + edge + (a < b ? ",.T.)" : ",.F.)"));
            }
            const auto wire = entity("EDGE_LOOP('',(" + loop + "))");
            const auto bound = entity("FACE_OUTER_BOUND(''," + wire + ",.T.)");
            const auto axis = direction(normal(solid, face));
            const auto ref = direction(unit(difference(solid.points[face[1]],solid.points[face[0]])));
            const auto frame = entity("AXIS2_PLACEMENT_3D(''," + points[face[0]] + "," + axis + "," + ref + ")");
            const auto plane = entity("PLANE(''," + frame + ")");
            if (!faces.empty()) faces += ',';
            faces += entity("ADVANCED_FACE('',(" + bound + ")," + plane + ",.T.)");
        }
        const auto shell = entity("CLOSED_SHELL('',(" + faces + "))");
        return entity("MANIFOLD_SOLID_BREP(''," + shell + ")");
    }

public:
    std::string write(const std::vector<Solid>& solids) {
        stream.imbue(std::locale::classic());
        stream << R"STEP(ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('Package'),'2;1');
FILE_NAME('package.step','2000-01-01T00:00:00',('HyperRoute'),('HyperRoute'),'HyperRoute','HyperRoute','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));
ENDSEC;
DATA;
)STEP";
        entity("APPLICATION_CONTEXT('automotive design')");
        entity("APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#1)");
        entity("PRODUCT_CONTEXT('',#1,'mechanical')");
        entity("PRODUCT('Package','Package','',(#3))");
        entity("PRODUCT_DEFINITION_FORMATION('','',#4)");
        entity("PRODUCT_DEFINITION_CONTEXT('part definition',#1,'design')");
        entity("PRODUCT_DEFINITION('design','',#5,#6)");
        entity("PRODUCT_DEFINITION_SHAPE('','',#7)");
        entity("(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.))");
        entity("(NAMED_UNIT(*) PLANE_ANGLE_UNIT() SI_UNIT($,.RADIAN.))");
        entity("(NAMED_UNIT(*) SI_UNIT($,.STERADIAN.) SOLID_ANGLE_UNIT())");
        entity("UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(1.E-7),#9,'distance_accuracy_value','')");
        entity("(GEOMETRIC_REPRESENTATION_CONTEXT(3) GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#12)) "
               "GLOBAL_UNIT_ASSIGNED_CONTEXT((#9,#10,#11)) REPRESENTATION_CONTEXT('','3D'))");
        entity("CARTESIAN_POINT('',(0.,0.,0.))");
        entity("AXIS2_PLACEMENT_3D('',#14,$,$)");
        std::string items = "#15";
        for (const auto& solid : solids) {
            items += ',';
            items += brep(solid);
        }
        auto rep = entity("ADVANCED_BREP_SHAPE_REPRESENTATION('',(" + items + "),#13)");
        entity("SHAPE_DEFINITION_REPRESENTATION(#8," + rep + ")");
        stream << "ENDSEC;\nEND-ISO-10303-21;\n";
        return std::move(stream).str();
    }
};

// The GLB has one indexed primitive for each material. The vertices on a
// sharp edge have a different normal for each adjacent face.
void word(std::string& bytes, std::uint32_t value) {
    for (unsigned i = 0; i < 32; i += 8)
        bytes.push_back(static_cast<char>((value >> i) & 255));
}

std::string glb(const std::vector<Solid>& solids) {
    std::ostringstream json, views, accessors;
    for (auto* out : {&json, &views, &accessors}) out->imbue(std::locale::classic());
    accessors << std::setprecision(17);
    json << R"({"asset":{"version":"2.0","generator":"HyperRoute package"},"scene":0,)"
         << R"("scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"name":"package","primitives":[)";
    std::string bin;
    unsigned id = 0;
    for (const auto material : {Body, Metal, Mark}) {
        if (id) json << ',';
        json << R"({"attributes":{"POSITION":)" << id << R"(,"NORMAL":)" << id+1
             << R"(},"indices":)" << id+2 << R"(,"material":)" << material << '}';
        std::string positions, normals, indices;
        std::array<float,3> lo{}, hi{};
        std::uint32_t count = 0;
        for (const auto& solid : solids) {
            if (solid.material != material) continue;
            for (const auto& face : solid.faces) {
                const auto n = normal(solid, face);
                const auto start = count;
                for (auto index : face) {
                    const auto p = solid.points[index];
                    // glTF uses meters and a positive Y axis up.
                    for (int k = 0; k < 3; ++k) {
                        const int axis = k == 0 ? 0 : 3-k;
                        const double sign = k == 2 ? -1 : 1;
                        const auto v = static_cast<float>(sign*p[axis]/1000);
                        lo[k] = count ? std::min(lo[k],v) : v;
                        hi[k] = count ? std::max(hi[k],v) : v;
                        word(positions, std::bit_cast<std::uint32_t>(v));
                        word(normals, std::bit_cast<std::uint32_t>(static_cast<float>(sign*n[axis])));
                    }
                    if (count >= start+2) {
                        word(indices, start);
                        word(indices, count-1);
                        word(indices, count);
                    }
                    ++count;
                }
            }
        }
        for (auto* data : {&positions, &normals, &indices}) {
            if (id) {
                accessors << ',';
                views << ',';
            }
            views << R"({"buffer":0,"byteOffset":)" << bin.size() << R"(,"byteLength":)" << data->size() << '}';
            bin += *data;
            accessors << R"({"bufferView":)" << id++ << R"(,"count":)";
            if (data == &indices) {
                accessors << indices.size()/4 << R"(,"componentType":5125,"type":"SCALAR")";
            } else {
                accessors << count << R"(,"componentType":5126,"type":"VEC3")";
                if (data == &positions)
                    accessors << R"(,"min":[)" << lo[0] << ',' << lo[1] << ',' << lo[2]
                              << R"(],"max":[)" << hi[0] << ',' << hi[1] << ',' << hi[2] << ']';
            }
            accessors << '}';
        }
    }
    json << R"(]}],"materials":[)"
         << R"({"name":"body","pbrMetallicRoughness":{"baseColorFactor":[0.035,0.042,0.052,1],"metallicFactor":0,"roughnessFactor":0.86}},)"
         << R"({"name":"leads","pbrMetallicRoughness":{"baseColorFactor":[0.72,0.74,0.76,1],"metallicFactor":1,"roughnessFactor":0.32}},)"
         << R"({"name":"pin1","pbrMetallicRoughness":{"baseColorFactor":[0.98,0.97,0.88,1],"metallicFactor":0,"roughnessFactor":0.8}}],)"
         << R"("buffers":[{"byteLength":)" << bin.size() << R"(}],"bufferViews":[)" << views.str()
         << R"(],"accessors":[)" << accessors.str() << "]}";
    auto header = json.str();
    while (header.size()%4) header += ' ';
    std::string result = "glTF";
    word(result, 2);
    word(result, static_cast<std::uint32_t>(28 + header.size() + bin.size()));
    word(result, static_cast<std::uint32_t>(header.size()));
    result += "JSON";
    result += header;
    word(result, static_cast<std::uint32_t>(bin.size()));
    result.append("BIN\0",4);
    result += bin;
    return result;
}

}  // namespace

Package3D generate_package_3d(const GeneratedFootprint& footprint) {
    auto solids = geometry(footprint);
    return {StepWriter().write(solids), glb(solids)};
}

}  // namespace kr
