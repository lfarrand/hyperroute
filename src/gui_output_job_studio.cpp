// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_output_job_studio.hpp"

#include "aperture_check.hpp"
#include "board_shapes.hpp"
#include "kr/assembly_view_3d.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <zlib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr::studio {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using detail::plot_json_string;
using std::string;
using std::to_string;
constexpr std::array<std::string_view, 9> formats{"gerber", "nc-drill", "ipc-2581",     "odb++",        "bom",
                                                  "cpl",    "drawings", "assembly-pdf", "assembly-html"};

void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

Json parse(std::string_view bytes) {
    Json root;
    string error;
    require(detail::StrictJsonParser(bytes).parse(root, error) && root.kind == Kind::Object,
            "Invalid studio JSON");
    return root;
}

const Json& field(const Json& object, const char* name, Kind kind) {
    const auto found = object.obj_val.find(name);
    require(found != object.obj_val.end() && found->second.kind == kind, "Missing or mistyped field");
    return found->second;
}

Names names(const Json& object, const char* key) {
    Names values;
    for (const auto& item : field(object, key, Kind::Array).arr_val)
        require(item.kind == Kind::String && values.insert(item.str_val).second,
                "Invalid or duplicate binding");
    return values;
}

string array(const Names& names) {
    string out = "[";
    for (const auto& name : names) {
        if (out.size() > 1) out += ',';
        out += plot_json_string(name);
    }
    return out + "]";
}

bool safe(const string& name) {
    return !name.empty() && name.front() != '.' && name.back() != '.' && name.back() != ' ' &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_+. ") ==
               string::npos;
}
} // namespace

string hrjob(const Pipeline& steps) {
    Names ids;
    string out = "{\"schema_version\":1,\"outputs\":[";
    for (const auto& s : steps) {
        require(safe(s.id) && ids.insert(s.id).second && !s.variants.empty(),
                "Invalid output ID or bindings");
        for (const auto& v : s.variants)
            require(v.empty() || safe(v), "Invalid variant");
        for (const auto& layer : s.layers)
            require(safe(layer), "Invalid layer");
        if (ids.size() > 1) out += ',';
        out += "{\"id\":" + plot_json_string(s.id) +
               ",\"format\":" + plot_json_string(formats.at(static_cast<std::size_t>(s.output))) +
               ",\"variants\":" + array(s.variants) + ",\"layers\":" + array(s.layers) + "}";
    }
    out += "]}\n";
    require(out.size() <= kMaxJobBytes, "Oversized pipeline");
    return out;
}

Pipeline parse_hrjob(std::string_view bytes) {
    require(bytes.size() <= kMaxJobBytes, "Oversized pipeline");
    const auto doc = parse(bytes);
    const auto& version = field(doc, "schema_version", Kind::Number);
    require(doc.obj_val.size() == 2 && version.is_int && version.int_val == 1, "Unsupported pipeline schema");
    Pipeline steps;
    for (const auto& row : field(doc, "outputs", Kind::Array).arr_val) {
        const auto& format = field(row, "format", Kind::String).str_val;
        const auto it = std::find(formats.begin(), formats.end(), format);
        require(it != formats.end() && row.obj_val.size() == 4, "Unknown output or field");
        steps.push_back({field(row, "id", Kind::String).str_val, static_cast<Output>(it - formats.begin()),
                         names(row, "variants"), names(row, "layers")});
    }
    hrjob(steps);
    return steps;
}

JobEditor::JobEditor(Pipeline initial) {
    hrjob(initial);
    history_.push_back(std::move(initial));
}
void JobEditor::edit(Pipeline next) {
    hrjob(next);
    if (next == steps()) return;
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(next));
    ++cursor_;
}
void JobEditor::add(Step s) {
    auto p = steps();
    p.push_back(std::move(s));
    edit(std::move(p));
}
void JobEditor::remove(std::size_t i) {
    auto p = steps();
    require(i < p.size(), "Missing output");
    p.erase(p.begin() + i);
    edit(std::move(p));
}
void JobEditor::move(std::size_t from, std::size_t to) {
    auto p = steps();
    require(to < p.size(), "Missing destination");
    auto s = std::move(p.at(from));
    p.erase(p.begin() + from);
    p.insert(p.begin() + to, std::move(s));
    edit(std::move(p));
}
void JobEditor::bind(std::size_t i, string variant, bool enabled) {
    auto p = steps();
    if (enabled)
        p.at(i).variants.insert(std::move(variant));
    else
        p.at(i).variants.erase(variant);
    edit(std::move(p));
}
void JobEditor::layers(std::size_t i, Names layers) {
    auto p = steps();
    p.at(i).layers = std::move(layers);
    edit(std::move(p));
}
bool JobEditor::undo() {
    if (!cursor_) return false;
    --cursor_;
    return true;
}
bool JobEditor::redo() {
    if (cursor_ + 1 == history_.size()) return false;
    ++cursor_;
    return true;
}

namespace {
// Preserve anchor identities across variant changes. A custom assembly
// instruction on an unpopulated footprint becomes an explicit DNP note.
// Resolve labels through the drawing sidecar rather than matching refdes text.
string fitted_notes(const DrawingSource& source, const Json& config, const FabDrawings& sheets) {
    const auto sidecar = parse(sheets.record);
    const auto& sources = field(sidecar, "sources", Kind::Object).obj_val;
    Names omitted;
    for (const auto& [id, label] : field(sidecar, "labels", Kind::Object).obj_val) {
        auto offset = id.find("/DNP/");
        if (offset == string::npos) continue;
        const auto& anchors = sources.at("bom/" + id.substr(offset + 5)).arr_val;
        for (const auto& anchor : anchors)
            omitted.insert(anchor.str_val);
    }
    auto result = source.drawing_template;
    const auto& calls = field(config, "callouts", Kind::Array).arr_val;
    // Work backwards to keep the parser's byte offsets valid.
    for (auto it = calls.rbegin(); it != calls.rend(); ++it) {
        if (!omitted.contains(field(*it, "anchor", Kind::String).str_val)) continue;
        const auto start = field(*it, "text", Kind::String).byte_start;
        auto end = start + 1;
        while (result.at(end) != '"')
            end += result.at(end) == '\\' ? 2 : 1;
        result.replace(start, end - start + 1, "\"DNP\"");
    }
    return result;
}
} // namespace

bool DrawingStudio::dirty(const DrawingSource& source) const {
    return rendered_ != source;
}
const FabDrawings& DrawingStudio::preview(const DrawingSource& source) {
    if (dirty(source)) {
        const auto config = parse(source.drawing_template);
        require(field(config, "variant", Kind::String).str_val == source.variant, "Wrong drawing variant");
        auto next = make_fab_drawings(source.board, source.drawing_template, source.approved_record);
        const auto effective = fitted_notes(source, config, next);
        if (effective != source.drawing_template)
            next = make_fab_drawings(source.board, effective, source.approved_record);
        rendered_ = source;
        sheets_ = std::move(next);
    }
    return sheets_;
}
const FabDrawings& DrawingStudio::current(const DrawingSource& source) const {
    require(!dirty(source) && sheets_.releasable(), "Stale or blocked drawings");
    return sheets_;
}

namespace {
string number(double x) {
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof buf, x, std::chars_format::fixed, 6);
    require(std::isfinite(x) && r.ec == std::errc{}, "Invalid coordinate");
    while (r.ptr[-1] == '0')
        --r.ptr;
    if (r.ptr[-1] == '.') --r.ptr;
    return string(buf, r.ptr);
}

string csv(const string& value) {
    string out = "\"";
    for (char c : value) {
        if (c == '"') out += c;
        out += c;
    }
    return out + "\"";
}

const auto& footprint(const GuiPcb& gui, const AssemblyPart& part) {
    const auto& fps = gui.board().footprints;
    auto it = std::find_if(fps.begin(), fps.end(),
                           [&](const auto& fp) { return fp.top_level_index == part.top_level_index; });
    require(it != fps.end(), "Missing footprint");
    return *it;
}

string table(const GuiPcb& gui, const AssemblyVariantReport& report, bool placement) {
    string out = placement ? "Reference,Value,Package,X_mm,Y_mm,Rotation_deg,Side\n"
                           : "Reference,Value,Package,MPN,Manufacturer,Qty\n";
    for (const auto& p : report.parts) {
        if (!(placement ? p.in_position_file : p.in_bom)) continue;
        out += csv(p.reference) + "," + csv(p.value) + "," + csv(p.package) + ",";
        if (placement)
            out += number(p.position_um.x / 1000) + "," + number(p.position_um.y / 1000) + "," +
                   number(footprint(gui, p).rotation_deg) + "," + (p.layer == "B.Cu" ? "Bottom" : "Top") +
                   "\n";
        else
            out += csv(p.mpn) + "," + csv(p.manufacturer) + ",1\n";
    }
    return out;
}

// Extruded board contours (including cutouts) and pad-envelope package
// proxies in mm. Faces of one body share an explosion direction and centre.
using Ring = std::vector<MechPoint>;
struct Face {
    int side, shade;
    std::vector<Ring> rings;
};
struct Scene {
    std::vector<Face> faces;
    MechPoint centre;
    double span;
};
void extrude(Scene& scene, const std::vector<Ring>& rings, double height, int side) {
    auto upper = rings;
    for (auto& ring : upper)
        for (auto& p : ring)
            p.z += height;
    scene.faces.push_back({side, 0, rings});
    scene.faces.push_back({side, 0, upper});
    for (std::size_t i = 0; i < rings.size(); ++i) {
        const auto& a = rings[i];
        const auto& b = upper[i];
        for (std::size_t j = 0; j < a.size(); ++j) {
            const auto k = (j + 1) % a.size();
            scene.faces.push_back({side, 1, {{a[j], a[k], b[k], b[j]}}});
        }
    }
}

Scene model(const GuiPcb& gui, const AssemblyVariantReport& report) {
    Scene scene{};
    std::vector<Ring> board;
    Box bounds;
    const double thickness = gui.board().stackup.board_thickness_um.value_or(1600) / 1000;
    for (const auto& loop : detail::density_contours(gui.board())) {
        Ring ring;
        for (auto p : loop) {
            bounds.add(p);
            ring.push_back({p.x / 1000, -p.y / 1000, -thickness / 2});
        }
        board.push_back(std::move(ring));
    }
    require(!bounds.empty() && thickness > 0, "No closed board outline or thickness");
    scene.centre = {(bounds.x0 + bounds.x1) / 2000, -(bounds.y0 + bounds.y1) / 2000, 0};
    scene.span = std::max({bounds.x1 - bounds.x0, bounds.y1 - bounds.y0, thickness * 1000}) / 1000;
    extrude(scene, board, thickness, 0);
    for (const auto& p : report.parts) {
        const auto& fp = footprint(gui, p);
        const int side = p.layer == "B.Cu" ? -1 : 1;
        Box b{-500, -500, 500, 500};
        for (const auto& pad : fp.pads) {
            b.add(pad.local_position_um - pad.size_um * 0.5);
            b.add(pad.local_position_um + pad.size_um * 0.5);
        }
        const double a = fp.rotation_deg * std::numbers::pi / 180;
        AssemblyTransform pose{{p.position_um.x / 1000, -p.position_um.y / 1000, side * thickness / 2},
                               {std::cos(a), std::sin(a), 0},
                               {-std::sin(a), std::cos(a), 0}};
        Ring ring;
        for (auto v : {Vec2{b.x0, b.y0}, Vec2{b.x1, b.y0}, Vec2{b.x1, b.y1}, Vec2{b.x0, b.y1}})
            ring.push_back(pose.apply({v.x / 1000, -v.y / 1000, 0}));
        extrude(scene, {ring}, side * 1.5, side);
    }
    return scene;
}

string scene_json(const Scene& s) {
    string out = "{\"units\":\"mm\",\"span\":" + number(s.span) + ",\"faces\":[";
    for (const auto& f : s.faces) {
        if (&f != &s.faces.front()) out += ',';
        out += "[" + to_string(f.side) + "," + to_string(f.shade) + ",[";
        for (const auto& ring : f.rings) {
            if (&ring != &f.rings.front()) out += ',';
            out += '[';
            for (const auto& p : ring) {
                if (&p != &ring.front()) out += ',';
                out +=
                    "[" + number(p.x - s.centre.x) + "," + number(p.y - s.centre.y) + "," + number(p.z) + "]";
            }
            out += ']';
        }
        out += "]]";
    }
    return out + "]}";
}

string html(const Scene& scene, const string& variant) {
    return R"(<!doctype html><meta charset="utf-8"><title>Assembly )" + variant + R"(</title>
<style>body{background:#102030;color:#edf6fa;font:16px system-ui;text-align:center}
canvas{width:min(96vw,1100px);touch-action:none;cursor:grab}input{vertical-align:middle}</style>
<h2>Assembly / )" +
           variant + R"(</h2><p>Package envelopes · Drag to orbit · Scroll to zoom</p>
<label>Explode <input id="spread" type="range" min="0" max="100" value="0"></label>
<button id="reset">Reset view</button><br><canvas id="view" width="1200" height="850"></canvas>
<script>
const scene=)" +
           scene_json(scene) + R"JS(;
const canvas=document.querySelector('canvas'),ctx=canvas.getContext('2d'),slider=document.querySelector('#spread');
let a,e,zoom;
function draw(){
 const c=Math.cos(a),s=Math.sin(a),u=Math.cos(e),v=Math.sin(e),scale=555*zoom/scene.span;
 const faces=scene.faces.map(([side,shade,rings])=>{
   let depth=0,n=0;
   const paths=rings.map(r=>r.map(([x,y,z])=>{
     z+=side*scene.span*slider.value/400;
     const b=x*s+y*c;
     depth+=z*v-b*u;n++;
     return [600+scale*(x*c-y*s),425-scale*(b*v+z*u)];
   }));
   return {order:(side*Math.sign(v))*scene.span*3+depth/n,paths,
           color:(side?['#ffc279','#b76d3e']:['#248d78','#15564e'])[shade]};
 });
 ctx.clearRect(0,0,1200,850);
 for(const f of faces.sort((a,b)=>a.order-b.order)){
   ctx.beginPath();
   for(const p of f.paths){ctx.moveTo(...p[0]);for(const q of p)ctx.lineTo(...q);ctx.closePath()}
   ctx.fillStyle=f.color;ctx.fill('evenodd');ctx.strokeStyle='#102030';ctx.stroke();
 }
}
function home(){a=.785;e=.62;zoom=1;slider.value=0;draw()}
canvas.onpointerdown=p=>canvas.setPointerCapture(p.pointerId);
canvas.onpointermove=p=>{if(canvas.hasPointerCapture(p.pointerId)){a+=p.movementX/120;e+=p.movementY/120;draw()}};
canvas.onwheel=p=>{p.preventDefault();zoom=Math.min(8,Math.max(.2,zoom*Math.exp(-p.deltaY/600)));draw()};
slider.oninput=draw;document.querySelector('#reset').onclick=home;home();
</script>)JS";
}

// Draw the same closed faces in a top, bottom or isometric projection.
string project(const Scene& scene, int view) {
    const double c = view == 2 ? std::sqrt(0.5) : 1, s = view == 2 ? c : 0;
    const double v = view == 2 ? std::sqrt(1.0 / 3) : view == 1 ? -1 : 1;
    const double u = view == 2 ? std::sqrt(2.0 / 3) : 0;
    const double scale = 155 / scene.span;
    std::multimap<double, string> layers;
    for (const auto& f : scene.faces) {
        string path = f.side ? (f.shade ? "0.7 0.42 0.24" : "1 0.76 0.47")
                             : (f.shade ? "0.08 0.34 0.31" : "0.14 0.55 0.47");
        path += " rg\n";
        double depth = 0;
        std::size_t n = 0;
        for (const auto& ring : f.rings) {
            for (const auto& p : ring) {
                const double x = p.x - scene.centre.x, y = p.y - scene.centre.y, b = x * s + y * c;
                path += number(140 + 260 * view + (x * c - y * s) * scale) + " " +
                        number(425 + (b * v + p.z * u) * scale) + (&p == &ring.front() ? " m " : " l ");
                depth += p.z * v - b * u;
                ++n;
            }
            path += "h\n";
        }
        layers.emplace((v < 0 ? -1 : 1) * f.side * scene.span * 3 + depth / n, path + "B*\n");
    }
    string out = "0.12 w 0.06 0.13 0.19 RG\n";
    for (const auto& entry : layers)
        out += entry.second;
    return out;
}

// Use the project's vector lettering so a reader never needs a font.
string label(double x, double y, const string& text, double width) {
    const double h = std::min(9., width / (1 + text.size()));
    schematic::Sheet sheet;
    sheet.texts.push_back(
        {schematic::Ink::Label, {x, -y}, text, h, false, 0, 0.5, {"label", "", h * 0.8, h, h * 0.11}});
    std::vector<DrawingBounds> bounds;
    std::vector<schematic::Stroke> strokes;
    require(audit_sheet(sheet, bounds, &strokes).unavailable.empty(), "Unsupported assembly label");
    string out = number(h * 0.11) + " w 0.06 0.13 0.19 RG 1 J\n";
    for (const auto& line : strokes) {
        const auto a = line.points.front(), b = line.points.back();
        out += number(a.x) + " " + number(-a.y) + " m " + number(b.x) + " " + number(-b.y) + " l S\n";
    }
    return out;
}

string stream(const string& data, const string& attributes = {}) {
    return "<< " + attributes + " /Length " + to_string(data.size()) + " >>\nstream\n" + data + "\nendstream";
}

string pdf(const Scene& scene, const AssemblyVariantReport& report) {
    const auto data = scene_json(scene);
    uLongf size = compressBound(data.size());
    string compressed(size, '\0');
    require(compress2(reinterpret_cast<Bytef*>(compressed.data()), &size,
                      reinterpret_cast<const Bytef*>(data.data()), data.size(), 9) == Z_OK,
            "Scene compression failed");
    compressed.resize(size);
    std::vector<string> objects{
        "<< /Type /Catalog /Pages 2 0 R /Names << /EmbeddedFiles << /Names [(scene.json) 3 0 R] >> >> >>", "",
        "<< /Type /Filespec /F (scene.json) /EF << /F 4 0 R >> >>",
        stream(compressed, "/Type /EmbeddedFile /Filter /FlateDecode")};
    string kids, page;
    auto finish = [&] {
        const auto id = objects.size() + 1;
        kids += to_string(id) + " 0 R ";
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 800 600] /Resources << >> /Contents " +
                          to_string(id + 1) + " 0 R >>");
        objects.push_back(stream(page));
    };
    auto header = [&] {
        return label(30, 575,
                     "ASSEMBLY / " + report.variant + " / " + to_string(report.parts.size()) +
                         " fitted / package envelopes",
                     735);
    };
    page = header();
    const std::array<string, 3> views{"Top", "Bottom", "Isometric"};
    for (int i = 0; i < 3; ++i)
        page += project(scene, i) + label(110 + 260 * i, 290, views[i], 160);
    int y = 258;
    for (const auto& part : report.parts) {
        if (!part.in_bom) continue;
        if (y < 25) {
            finish();
            page = header();
            y = 535;
        }
        if (y == 258 || y == 535) {
            page += label(30, y, "Reference", 110) + label(155, y, "Value", 170) +
                    label(340, y, "Package", 210) + label(560, y, "MPN", 210);
            y -= 18;
        }
        page += label(30, y, part.reference, 110) + label(155, y, part.value, 170) +
                label(340, y, part.package, 210);
        if (!part.mpn.empty()) page += label(560, y, part.mpn, 210);
        y -= 16;
    }
    finish();
    objects[1] =
        "<< /Type /Pages /Count " + to_string((objects.size() - 4) / 2) + " /Kids [ " + kids + "] >>";
    const string count = to_string(objects.size() + 1);
    string bytes = "%PDF-1.4\n%\xe2\xe3\xcf\xd3\n", xref = "xref\n0 " + count + "\n0000000000 65535 f \n";
    for (std::size_t i = 0; i < objects.size(); ++i) {
        auto offset = to_string(bytes.size());
        xref += string(10 - offset.size(), '0') + offset + " 00000 n \n";
        bytes += to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    return bytes + xref + "trailer\n<< /Size " + count + " /Root 1 0 R >>\nstartxref\n" +
           to_string(bytes.size()) + "\n%%EOF\n";
}

Files render(const Step& step, const GuiDesign& design, const GuiPcb& gui,
             const AssemblyVariantReport& report, const std::map<string, DrawingStudio>& drawings,
             const std::map<string, DrawingSource>& sources, const Fabricator& fabricate) {
    const auto& v = report.variant;
    switch (step.output) {
    case Output::Bom:
        return {{"bom.csv", table(gui, report, false)}};
    case Output::Cpl:
        return {{"cpl.csv", table(gui, report, true)}};
    case Output::AssemblyPdf:
        return {{"assembly.pdf", pdf(model(gui, report), report)}};
    case Output::AssemblyHtml:
        return {{"assembly.html", html(model(gui, report), v)}};
    case Output::Drawings: {
        const auto& source = sources.at(v);
        require(source.board == design.board && source.variant == v, "Drawings do not match the design");
        const auto& sheets = drawings.at(v).current(source);
        Files files{{"drawings.pdf", sheets.pdf}, {"drawing.json", sheets.record}};
        for (const auto& [name, svg] : sheets.svg)
            files.emplace(name + ".svg", svg);
        return files;
    }
    default:
        require(bool(fabricate), "Missing fabrication adapter");
        JobRequest job;
        job.request_id = step.id;
        job.document_id = report.board_sha256;
        job.args = {string(formats.at(static_cast<std::size_t>(step.output))), v};
        for (const auto& layer : step.layers) {
            require(gui.board().find_layer(layer) != nullptr, "Unknown output layer");
            job.args.push_back(layer);
        }
        return fabricate(job, design, report);
    }
}
} // namespace

Release run(const Pipeline& pipeline, const GuiSnapshot& snapshot,
            const std::map<string, DrawingStudio>& drawings, const std::map<string, DrawingSource>& sources,
            const Fabricator& fabricate, const Files& previous) {
    require(!pipeline.empty(), "No outputs");
    const auto job = hrjob(pipeline);
    GuiPcb gui;
    require(bool(snapshot.design), "Missing design");
    const auto& design = *snapshot.design;
    gui.load(snapshot, true);
    Release out;
    std::map<string, AssemblyVariantReport> reports;
    std::map<string, OrderCategory> categories;
    constexpr std::array types{OrderCategory::Gerber,  OrderCategory::Drill,   OrderCategory::Ipc2581,
                               OrderCategory::Odb,     OrderCategory::Bom,     OrderCategory::Placement,
                               OrderCategory::Drawing, OrderCategory::Drawing, OrderCategory::Drawing};
    for (const auto& step : pipeline)
        for (const auto& v : step.variants) {
            if (!reports.contains(v)) {
                AssemblyVariantOptions options;
                options.variant = v;
                options.project_json = design.project.value_or("{}");
                options.exclude_dnp = true;
                auto report = audit_assembly_variant(gui.board(), options);
                std::erase_if(report.parts, [](const auto& p) { return p.dnp; });
                Names refs;
                for (const auto& p : report.parts)
                    require(!p.reference.empty() && refs.insert(p.reference).second,
                            "Ambiguous assembly reference");
                reports.emplace(v, std::move(report));
            }
            auto files = render(step, design, gui, reports.at(v), drawings, sources, fabricate);
            require(!files.empty(), "Empty output");
            for (auto& [name, bytes] : files) {
                const string path = step.id + "/" + (v.empty() ? "base" : "variant-" + v) + "/" + name;
                require(safe(name) && !bytes.empty() && out.files.emplace(path, std::move(bytes)).second,
                        "Invalid output file");
                categories[path] = types.at(static_cast<std::size_t>(step.output));
            }
        }
    string manifest = "{\"schema_version\":1,\"job_sha256\":" + plot_json_string(input_sha256(job)) +
                      ",\"board_sha256\":" + plot_json_string(input_sha256(design.board)) +
                      ",\"project_sha256\":" + plot_json_string(input_sha256(design.project.value_or("{}"))) +
                      ",\"files\":[";
    for (const auto& [path, bytes] : out.files) {
        if (manifest.back() != '[') manifest += ',';
        manifest += "{\"path\":" + plot_json_string(path) +
                    ",\"sha256\":" + plot_json_string(input_sha256(bytes)) +
                    ",\"bytes\":" + to_string(bytes.size()) + "}";
    }
    manifest += "]}\n";
    out.manifest_sha256 = input_sha256(manifest);
    out.files["jobset-manifest.json"] = manifest;
    categories["jobset-manifest.json"] = OrderCategory::Manifest;
    for (const auto& old : previous)
        categories.try_emplace(old.first, OrderCategory::Other);
    for (const auto& [path, category] : categories) {
        OrderFile file;
        file.path = path;
        file.category = category;
        if (out.files.contains(path)) {
            const auto& data = out.files.at(path);
            file.sha256 = input_sha256(data);
            file.bytes = data.size();
            if (previous.contains(path))
                file.change = data == previous.at(path) ? OrderChange::Unchanged : OrderChange::Modified;
        } else
            file.change = OrderChange::Removed;
        file.diff = order_change_label(file.change);
        out.review.push_back(std::move(file));
    }
    return out;
}
} // namespace kr::studio
