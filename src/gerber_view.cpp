// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_reader.hpp"
#include "aperture_check.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>

#include "gerber_zip.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {
namespace fs = std::filesystem;
using namespace gerber_zip;
using detail::JsonValue;
using Files = std::map<std::string, std::string>;
using Text = std::string_view;

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

std::string bytes(const fs::path& path, std::uintmax_t limit) {
    require(fs::is_regular_file(fs::symlink_status(path)), "Expected a regular file");
    const auto size = fs::file_size(path);
    require(size <= limit, "File size limit");
    std::ifstream in(path, std::ios::binary);
    std::string data(static_cast<std::size_t>(size), '\0');
    if (!in.read(data.data(), static_cast<std::streamsize>(size)) || in.peek() != EOF)
        throw std::runtime_error("Cannot read " + path.string());
    return data;
}

Files load(const fs::path& path, const fs::path& audit, GerberView& view) {
    Files files;
    std::set<std::string> names;
    auto accept = [&](std::string name, std::string data) {
        const auto key = lower(name);
        require(!key.ends_with(".zip") && !data.starts_with("PK\003\004") && !data.starts_with("PK\005\006"),
                "Nested ZIP file");
        require(names.insert(key).second, "Duplicate file name");
        files.emplace(std::move(name), std::move(data));
    };
    if (lower(path.extension().string()) == ".zip" && !fs::is_directory(path)) {
        view.inputs.push_back(path);
        gerber_zip::read(bytes(path, max_archive), accept);
    } else {
        auto root = path;
        if (!fs::is_directory(path)) {
            require(path.filename() == "release-manifest.json" && fs::is_regular_file(path),
                    "Select a folder, release-manifest.json or ZIP file");
            root = path.has_parent_path() ? path.parent_path() : fs::path(".");
        }
        require(!fs::is_symlink(root), "Symbolic link in plot folder");
        std::size_t remaining = max_total;
        unsigned entries = 0;
        for (const auto& file : fs::recursive_directory_iterator(root)) {
            require(++entries <= max_files, "File count limit");
            const auto name = file.path().lexically_relative(root).generic_string();
            check_path(name);
            require(!file.is_symlink(), "Symbolic link in plot folder");
            if (file.is_directory()) continue;
            if (!audit.empty() && fs::absolute(file.path()).lexically_normal() == fs::absolute(audit).lexically_normal())
                continue;
            view.inputs.push_back(file.path());
            auto data = bytes(file.path(), std::min<std::size_t>(max_file, remaining));
            remaining -= data.size();
            accept(name, std::move(data));
        }
    }
    return files;
}

JsonValue object(Text data) {
    JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(data).parse(root, error) || root.kind != JsonValue::Kind::Object)
        throw std::invalid_argument("Invalid JSON object " + error);
    return root;
}

const JsonValue& field(const JsonValue& obj, const char* name) {
    static const JsonValue missing;
    const auto it = obj.obj_val.find(name);
    return it == obj.obj_val.end() ? missing : it->second;
}

// The browser gets text and numbers only. No file text goes into executable code.
std::string escape(Text text) {
    std::string result;
    for (char c : text) {
        if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else if (c == '&') result += "&amp;";
        else result += c;
    }
    return result;
}

Text trim(Text s) {
    while (!s.empty() && detail::is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && detail::is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

Text take(Text& source, char separator) {
    const auto split = source.find(separator);
    const auto part = source.substr(0, split);
    source.remove_prefix(split == Text::npos ? source.size() : split + 1);
    return trim(part);
}

bool words(Text s, bool drill) {
    while (!s.empty()) {
        const auto type = s.front();
        s.remove_prefix(1);
        auto n = s.find_first_not_of("0123456789.+-");
        if (n == Text::npos) n = s.size();
        if (!n || n > 18) return false;
        if (type == 'G' || type == 'D') {
            int v = 0;
            const auto parsed = std::from_chars(s.data(), s.data() + n, v);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + n) return false;
            if (drill) {
                if (type != 'G' || (v != 0 && v != 1 && v != 85) || n != 2) return false;
                if (v == 85 && (s.size() == n || (s[n] != 'X' && s[n] != 'Y'))) return false;
            } else if (type == 'D') {
                if (v < 1 || (v > 3 && v < 10)) return false;
            } else if ((v < 1 || v > 3) && v != 36 && v != 37 && v != 74 && v != 75 && v != 90) return false;
        } else if (type != 'X' && type != 'Y' && (drill || (type != 'I' && type != 'J'))) return false;
        s.remove_prefix(n);
    }
    return true;
}

// The batch reader ignores some commands. Check the entire file before it can draw a layer.
void check_commands(Text source, bool drill, InputBudget& budget) {
    bool absolute = false, ended = false, units = false, header = false, cutting = false;
    std::string unsupported;
    while (!(source = trim(source)).empty()) {
        budget.expand(1, 1);
        const bool extended = !drill && source.front() == '%';
        if (extended) source.remove_prefix(1);
        auto cmd = take(source, drill ? '\n' : extended ? '%' : '*');
        require(!cmd.empty() && cmd.size() <= (drill ? 512u : 8192u), "Empty or long command");
        bool valid = false;
        if (drill) {
            if (cmd.starts_with(';')) continue;
            if (cmd == "M48") header = true;
            if (cmd == "%" || cmd == "M95") header = false;
            if (cmd == "M15") cutting = true;
            if (cmd == "M16" || cmd == "M17") cutting = false;
            if (cmd == "G90" || cmd == "ICI,OFF") absolute = true;
            if (cmd == "METRIC" || cmd == "INCH" || cmd == "METRIC,LZ" || cmd == "METRIC,TZ" ||
                cmd == "INCH,LZ" || cmd == "INCH,TZ" || cmd == "M71" || cmd == "M72") {
                require(!units, "Repeated unit command");
                units = valid = true;
            } else if (cmd.starts_with('T')) {
                const auto p = cmd.find_first_not_of("0123456789", 1);
                valid = cmd.size() > 1 && (p == cmd.npos || (p > 1 && cmd[p] == 'C' && p + 1 < cmd.size() &&
                                                            cmd.find_first_not_of("0123456789.", p + 1) == cmd.npos));
            } else if (cmd == "%" || cmd == "M48" || cmd == "M95" || cmd == "G05" || cmd == "FMAT,2" ||
                       cmd == "G90" || cmd == "ICI,OFF" || cmd == "M15" || cmd == "M16" || cmd == "M17" ||
                       cmd == "M30" || cmd == "M00") valid = true;
            else valid = !header && absolute && units && words(cmd, true);
        } else if (extended) {
            require(cmd.ends_with('*'), "Unterminated command");
            cmd.remove_suffix(1);
            if (cmd.starts_with("AM")) {
                take(cmd, '*');
                valid = true;
                unsigned count = 0;
                while (!cmd.empty()) {
                    auto block = take(cmd, '*');
                    if (block.starts_with("0 ")) continue;
                    require(++count <= 16 && block.size() <= 4096, "Aperture macro limit");
                    if (!block.starts_with("1,") && !block.starts_with("20,") && !block.starts_with("21,") &&
                        !block.starts_with("4,")) {
                        cmd = block;
                        valid = false;
                        break;
                    }
                }
            } else if (cmd.find('*') == cmd.npos && cmd.size() <= 512) {
                if (cmd.starts_with("FS")) {
                    valid = !absolute && cmd.size() == 10 && cmd[3] == 'A' && cmd[4] == 'X' && cmd[7] == 'Y';
                    absolute |= valid;
                } else if (cmd == "MOMM" || cmd == "MOIN") {
                    valid = !units;
                    units = true;
                } else {
                    valid = (cmd.starts_with("ADD") && cmd.size() > 4) || cmd.starts_with("TF.") ||
                            cmd.starts_with("TA.") || cmd.starts_with("TO.") || cmd == "TD" ||
                            cmd.starts_with("TD.") || cmd == "LPD" || cmd == "LPC" ||
                            (cmd.size() > 2 && (cmd.starts_with("LR") || cmd.starts_with("LS"))) ||
                            cmd == "LMN" || cmd == "LMX" ||
                            cmd == "LMY" || cmd == "LMXY";
                }
            }
        } else {
            valid = cmd.starts_with("G04") || cmd == "M02" || cmd == "M00" || words(cmd, false);
        }
        if (!valid || ended) {
            if (!unsupported.empty()) unsupported += ", ";
            unsupported += cmd.substr(0, 100);
            require(unsupported.size() < 4096, "Too many unsupported commands");
        }
        ended |= cmd == "M00" || cmd == (drill ? "M30" : "M02");
    }
    if (!unsupported.empty()) throw std::invalid_argument("Unsupported command or coordinate mode " + unsupported);
    require(absolute && units, "Explicit units and absolute coordinates are necessary");
    require(!cutting && !header, "Incomplete drill file");
    require(ended, "Missing end command");
}

struct Layer {
    std::string label, color;
    bool visible = true;
    Box bounds;
    std::ostringstream data;

    Layer() {
        data.imbue(std::locale::classic());
        data << std::setprecision(15);
    }
    void add(const Shape& s, bool clear = false) {
        bounds.add(s.bbox());
        // A circle is a zero-length capsule. A polygon has at least three points.
        data << '[' << clear << ',';
        if (s.holes.empty()) data << "null,";
        else {
            data << '[';
            for (const auto& hole : s.holes) {
                data << '[';
                for (auto p : hole.pts) data << p.x << ',' << p.y << ',';
                data << "],";
            }
            data << "],";
        }
        if (s.kind == Shape::Kind::Polygon) {
            data << "0";
            for (auto p : s.pts) data << ',' << p.x << ',' << p.y;
        } else {
            const auto end = s.kind == Shape::Kind::Circle ? s.a : s.b;
            data << s.r << ',' << s.a.x << ',' << s.a.y << ',' << end.x << ',' << end.y;
        }
        data << "],";
    }
};

Layer plot(const std::string& name, Text text, const GerberManifestFile& declared, InputBudget& budget) {
    Layer layer;
    const auto key = lower(name);
    const bool drill = declared.role == GerberFileRole::Drill || key.ends_with(".drl") ||
                       key.ends_with(".xln") || key.ends_with(".exc");
    text = trim(text);
    require(drill || text.starts_with('%') || text.starts_with("G04"), "Unsupported file");
    check_commands(text, drill, budget);
    if (drill) {
        auto d = parse_excellon_drill(text, name, budget);
        if (d.plating == GerberDrillPlating::Unknown) d.plating = declared.plating;
        if (d.plating == GerberDrillPlating::Unknown) {
            if (key.ends_with("-npth.drl")) d.plating = GerberDrillPlating::NonPlated;
            if (key.ends_with("-pth.drl")) d.plating = GerberDrillPlating::Plated;
        }
        require(d.plating != GerberDrillPlating::Unknown, "Unknown drill plating");
        require(declared.plating == GerberDrillPlating::Unknown || d.plating == declared.plating,
                "Drill plating differs from the job");
        const bool plated = d.plating == GerberDrillPlating::Plated;
        layer.label = plated ? "Plated drills" : "Non-plated drills";
        layer.color = plated ? "#f8fafc" : "#fc78ba";
        if (!d.cuts.empty()) layer.label += " and slots";
        for (const auto& h : d.holes) layer.add(h.shape());
    } else {
        auto g = parse_gerber_layer(text, name, budget, false, true);
        if (g.role == GerberFileRole::Other) g.role = declared.role;
        if (g.copper_index < 0) g.copper_index = declared.copper_index;
        require(declared.role == GerberFileRole::Other || g.role == declared.role, "Layer function differs from the job");
        require(declared.copper_index < 0 || g.copper_index == declared.copper_index, "Copper index differs from the job");
        const auto attr = g.file_attributes.find(".FileFunction");
        const std::string function = attr == g.file_attributes.end() ? "" : attr->second;
        layer.label = function;
        const bool bottom = function.find(",Bot") != function.npos || key.ends_with(".gbl");
        if (g.role == GerberFileRole::Copper || key.ends_with(".gtl") || key.ends_with(".gbl")) {
            if (function.empty()) {
                if (g.copper_index >= 0) layer.label = "Copper L" + std::to_string(g.copper_index + 1);
                else layer.label = bottom ? "Copper Bottom" : "Copper Top";
            }
            layer.color = bottom ? "#61acf5" : g.copper_index > 0 ? "#cb92ff" : "#ffad59";
        } else if (g.role == GerberFileRole::Profile || key.ends_with(".gm1") || key.ends_with(".gko")) {
            layer.label = "Edge.Cuts";
            layer.color = "#ffe968";
        } else if (g.role == GerberFileRole::SolderMask || key.ends_with(".gts") || key.ends_with(".gbs")) {
            layer.label = "Mask openings " + function;
            layer.color = "#36daba";
            layer.visible = false;
        } else if (g.role == GerberFileRole::Silkscreen || key.ends_with(".gto") || key.ends_with(".gbo")) {
            layer.label = "Silkscreen " + function;
            layer.color = "#e0f0f9";
            layer.visible = false;
        } else {
            require(!function.empty(), "Unknown layer function");
            layer.color = "#9caebe";
            layer.visible = false;
        }
        require(!g.file_polarity_negative || g.role == GerberFileRole::SolderMask, "Unsupported negative film");
        for (const auto& op : g.ops) layer.add(op.shape, op.polarity == GerberPolarity::Clear);
    }
    return layer;
}

// The report uses micrometers and the same origin as the plots.
std::string markers(const fs::path& audit) {
    if (audit.empty()) return "<p>No audit file.</p>";
    const auto root = object(bytes(audit, max_file));
    const auto& report = root.obj_val.contains("connectivity") ? field(root, "connectivity") : root;
    std::ostringstream list;
    list.imbue(std::locale::classic());
    list << std::setprecision(15);
    unsigned count = 0;
    auto mark = [&](const JsonValue& point, const std::string& label) {
        const auto& x = field(point, "x_um");
        const auto& y = field(point, "y_um");
        require(x.kind == JsonValue::Kind::Number && y.kind == JsonValue::Kind::Number &&
                std::abs(x.num_val) <= 1e9 && std::abs(y.num_val) <= 1e9, "Invalid audit point");
        require(++count <= 20000 && list.tellp() < 8 * 1024 * 1024, "Audit marker limit");
        list << "<button data-x=\"" << x.num_val << "\" data-y=\"" << y.num_val << "\">"
             << escape(label + " " + field(point, "pad").str_val) << "</button>\n";
    };
    bool recognized = false;
    auto group = [&](const JsonValue& parent, const char* key, const char* kind) {
        if (!parent.obj_val.contains(key)) return;
        const auto& entries = field(parent, key);
        require(entries.kind == JsonValue::Kind::Array, "Invalid audit list");
        recognized = true;
        for (const auto& f : entries.arr_val) {
            std::string label = kind;
            for (auto id : {"code", "layer", "net", "hole_class", "message"})
                if (const auto& s = field(f, id).str_val; !s.empty()) label += " " + s;
            for (const auto& net : field(f, "nets").arr_val) label += " " + net.str_val;
            const auto& pads = field(f, "pads").arr_val;
            if (pads.empty()) mark(f, label);
            else for (const auto& pad : pads) mark(pad, label);
        }
    };
    group(report, "opens", "Open");
    group(report, "shorts", "Short");
    group(report, "unmatched_test_points", "Unmatched test point");
    group(report, "eroded_opens", "Open after erosion");
    group(report, "fragile_sliver_connections", "Sliver");
    const auto& profile = field(report, "fab_profile_audit");
    group(profile, "hard_limit_findings", "Limit");
    if (!report.obj_val.contains("fragile_sliver_connections"))
        group(field(profile, "eroded_connectivity"), "sliver_findings", "Sliver");
    require(recognized, "No fabrication audit data");
    return "<p>" + escape(audit.filename().string()) + " · " + std::to_string(count) +
           " markers. Check the plot revision and origin.</p>" + list.str();
}

struct Manifest {
    std::ostringstream rejected, notes;
    std::set<std::string> excluded;
    std::map<std::string, GerberManifestFile> declarations;
    void reject(const std::string& name, const std::string& reason) {
        rejected << "<li>" << escape(name) << " — " << escape(reason) << "</li>\n";
        excluded.insert(name);
    }

    void check(const Files& files) {
        for (const auto& [name, data] : files) {
            const auto prefix = name.substr(0, name.rfind('/') + 1);
            const auto base = name.substr(prefix.size());
            try {
                if (base == "release-manifest.json") {
                    const auto root = object(data);
                    const auto& entries = field(root, "files").arr_val;
                    require(field(root, "kind").str_val == "hyperroute-release-manifest" &&
                            !entries.empty() && entries.size() <= max_files, "Invalid release manifest");
                    std::set<std::string> listed;
                    for (const auto& entry : entries) {
                        const auto& path = field(entry, "path").str_val;
                        check_path(path);
                        const auto full = prefix + path;
                        require(listed.insert(full).second, "Duplicate manifest path");
                        const auto it = files.find(full);
                        if (it == files.end()) reject(full, "Missing release file");
                        else if (field(entry, "sha256").str_val != input_sha256(it->second) ||
                                 field(entry, "bytes").num_val != static_cast<double>(it->second.size()))
                            reject(full, "Release digest or size mismatch");
                    }
                    for (const auto& [path, unused] : files)
                        if (path != name && !listed.contains(path)) reject(path, "Outside the release manifest");
                } else if (name.ends_with(".gbrjob") || base == "manifest.json") {
                    const auto job = parse_gerber_job(data, name);
                    require(job.files.size() <= max_files, "Job file limit");
                    for (const auto& f : job.files) {
                        check_path(f.path);
                        if (!files.contains(prefix + f.path)) reject(prefix + f.path, "Missing job file");
                        else if (!declarations.emplace(prefix + f.path, f).second)
                            reject(prefix + f.path, "Duplicate job file");
                    }
                } else if (!name.ends_with(".d356") && !name.ends_with("-positions.csv")) continue;
                notes << "<li>" << escape(name) << " (reference file)</li>\n";
                excluded.insert(name);
            } catch (const std::exception& e) {
                reject(name, e.what());
            }
        }
    }
};

constexpr Text head = R"VIEW(<!doctype html>
<html lang="en"><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'none'; base-uri 'none'; form-action 'none'">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Gerber inspector · HyperRoute</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#0a121a;color:#edf4fa;font:14px/1.45 system-ui,sans-serif;height:100dvh;display:flex;flex-direction:column}
header,nav{display:flex;align-items:center;gap:10px;flex-wrap:wrap;padding:10px 16px;background:#14212d;border-bottom:1px solid #304354}
header b{color:#75e6c3;letter-spacing:.11em;font-size:12px}header span{margin-left:auto;color:#b3c8d9}
main{display:grid;grid-template-columns:min(340px,38%) 1fr;min-height:0;flex:1}
aside{background:#111d29;overflow:auto;overflow-wrap:anywhere;padding:0 14px 20px}
h2{font-size:15px;margin:16px 0 8px}p,small,li{color:#b3c8d9}ul{padding-left:20px}
label{display:block;padding:7px 4px;border-bottom:1px solid #283847;cursor:pointer}
input{accent-color:#72e5c0;vertical-align:middle;margin-right:9px}
aside label{border-left:6px solid var(--ink);padding-left:8px}
canvas{background:#0a121a}
label small{display:block;margin-left:26px}label:hover,button:hover:not([aria-pressed=true]){background:#2c4153}
button{background:#1a2b3b;border:1px solid #8da4b9;color:inherit;padding:7px 12px;border-radius:5px;cursor:pointer;font:inherit}
[aria-pressed=true]{background:#7ce8c5;color:#09211d;font-weight:600}
#issues button{display:block;text-align:left;width:100%;margin-bottom:5px;overflow-wrap:anywhere}
#issues button[aria-pressed=true]{background:#ffc0b7}
output{font:13px monospace;margin-left:auto;color:#a4ead9}
section{min-width:0;min-height:0;position:relative}
canvas{width:100%;height:100%;display:block;cursor:crosshair;touch-action:none}
#status{position:absolute;left:12px;bottom:12px;max-width:95%;background:#101f2eee;padding:8px;pointer-events:none;overflow-wrap:anywhere}
#banner{background:#17463d;padding:9px 16px;font-weight:600}#banner.bad{background:#8b332e}
.bad li{color:#ffc0b7}strong{font-size:16px}
@media(max-width:640px){main{grid-template-columns:1fr;grid-template-rows:1fr 42%}aside{grid-row:2}header span{display:none}nav{gap:4px}button{padding:5px}}
body{font-variant-numeric:tabular-nums}
:focus-visible{outline:3px solid #ffdc70;outline-offset:1px}
canvas:focus-visible{outline-offset:-4px}
button[aria-pressed=true]{text-decoration:underline}
nav{max-height:32vh;overflow:auto}
@media (prefers-color-scheme: dark){:root{color-scheme:dark}}
@media (prefers-color-scheme: light){
  :root{color-scheme:light}
  body,header,nav,aside,#status{color:#142233;background:#f7fafc}
  header b,output{color:#005743}
  header span,p,small,li{color:#35495b}
  button{background:white;border-color:#526579}
  label:hover,button:hover:not([aria-pressed=true]){background:#e2edf4}
  #banner{color:white}
  .bad li{color:#922621}
  input{accent-color:#006854}
  :focus-visible{outline-color:#00459a}
  canvas:focus-visible{outline-color:#ffdc70}
}
@media (prefers-contrast: more){
  button,label,header,nav{border-color:currentColor}
  #status{background:Canvas;color:CanvasText;border:1px solid}
}
@media (forced-colors: active){
  :focus-visible{outline-color:Highlight}
  [aria-pressed=true]{border:3px double ButtonText}
}
@media (prefers-reduced-motion: reduce){*{animation:none;transition:none;scroll-behavior:auto}}
</style>
<header><b>HYPERROUTE</b><strong>Gerber inspector</strong><span>Local file · Gerber and Excellon</span></header>
)VIEW";

constexpr Text controls = R"VIEW(
<nav>
<button id="top" aria-pressed="true">Top</button><button id="bottom" aria-pressed="false">Bottom · mirrored X</button>
<button id="fit">Fit (F)</button><button id="minus" aria-label="Zoom out">−</button><button id="plus" aria-label="Zoom in">+</button>
<button data-pan="ArrowLeft" aria-label="Pan left">←</button><button data-pan="ArrowUp" aria-label="Pan up">↑</button>
<button data-pan="ArrowDown" aria-label="Pan down">↓</button><button data-pan="ArrowRight" aria-label="Pan right">→</button>
<button id="clear">Clear marker</button>
<label><input id="overlay" type="checkbox" checked>Audit</label>
<output id="cursor">Plot coordinates · mm</output></nav>
<main><aside><h2>Manifest</h2>
)VIEW";

constexpr Text script = R"VIEW(;
const byId = id => document.getElementById(id);
const canvas = byId('board'), ctx = canvas.getContext('2d');
const film = document.createElement('canvas'), ink = film.getContext('2d');
const toggles = [...document.querySelectorAll('aside input')];
const points = [...document.querySelectorAll('#issues button')].map(button =>
    ({button, x:Number(button.dataset.x), y:Number(button.dataset.y)}));
const statusText = byId('status'), overlay = byId('overlay');
let x, y, scale, side = 1, chosen = null, drag = null;
const sx = a => canvas.width/2 + side * (a-x)*scale;
const sy = b => canvas.height/2 - (b-y)*scale;
const plot = (u,v) => [x + side*(u-canvas.width/2)/scale, y - (v-canvas.height/2)/scale];
const mm = (a,b) => 'X '+(a/1000).toFixed(6)+'   Y '+(b/1000).toFixed(6)+' mm';

function paint(){
    ctx.clearRect(0,0,canvas.width,canvas.height);
    for (let i=0; i<layers.length; ++i) {
        if (!toggles[i].checked) continue;
        ink.resetTransform();
        ink.clearRect(0,0,film.width,film.height);
        ink.setTransform(side*scale,0,0,-scale,sx(0),sy(0));
        ink.strokeStyle = ink.fillStyle = toggles[i].parentElement.style.getPropertyValue('--ink');
        ink.lineCap = 'round';
        for (const op of layers[i]) {
            const [clear,holes,r,a,b,c,d] = op;
            ink.globalCompositeOperation = clear ? 'destination-out' : 'source-over';
            // A hole in an aperture preserves all earlier marks on this layer.
            if (holes) {
                ink.save();
                ink.beginPath();
                ink.rect(x-canvas.width/scale,y-canvas.height/scale,2*canvas.width/scale,2*canvas.height/scale);
                for (const ring of holes) {
                    ink.moveTo(ring[0],ring[1]);
                    for (let j=2;j<ring.length;j+=2) ink.lineTo(ring[j],ring[j+1]);
                    ink.closePath();
                }
                ink.clip('evenodd');
            }
            ink.beginPath();
            if (r && a===c && b===d) {
                ink.arc(a,b,r,0,Math.PI*2);
                ink.fill();
            } else if (r) {
                ink.lineWidth = 2*r;
                ink.moveTo(a,b);
                ink.lineTo(c,d);
                ink.stroke();
            } else {
                ink.moveTo(a,b);
                for (let j=5;j<op.length;j+=2) ink.lineTo(op[j],op[j+1]);
                ink.fill('evenodd');
            }
            if (holes) ink.restore();
        }
        ctx.globalAlpha = .78;
        ctx.drawImage(film,0,0);
    }
    ctx.globalAlpha = 1;
    if (overlay.checked) for (const p of points) {
        ctx.beginPath();
        ctx.arc(sx(p.x),sy(p.y),p===chosen?11:6,0,2*Math.PI);
        ctx.strokeStyle = p===chosen?'#fff':'#ff5368';
        ctx.lineWidth = 2.5;
        ctx.stroke();
    }
    const message = !layers.length ? 'No accepted layers' :
        !toggles.some(t=>t.checked) ? 'All layers are off' :
        chosen && overlay.checked ? chosen.button.textContent+' · '+mm(chosen.x,chosen.y) :
        'Drag or use arrows to pan · Wheel or +/− to zoom · F to fit';
    if(statusText.textContent!==message) statusText.textContent=message;
}
function fit(){
    const [a,b,c,d] = bounds;
    x=(a+c)/2; y=(b+d)/2;
    scale=.87*Math.min(canvas.width/Math.max(1,c-a),canvas.height/Math.max(1,d-b));
    paint();
}
function resize(){
    film.width=canvas.width=canvas.clientWidth;
    film.height=canvas.height=canvas.clientHeight;
    fit();
}
function face(sign){
    side=sign;
    byId('top').setAttribute('aria-pressed',side===1);
    byId('bottom').setAttribute('aria-pressed',side===-1);
    paint();
}
function zoom(factor,u=canvas.width/2,v=canvas.height/2){
    const [a,b]=plot(u,v);
    scale=Math.max(1e-9,Math.min(50,scale*factor));
    const [c,d]=plot(u,v);
    x+=a-c; y+=b-d;
    paint();
}
function select(p){
    if(chosen) chosen.button.setAttribute('aria-pressed',false);
    chosen=p;
    overlay.checked=true;
    p.button.setAttribute('aria-pressed',true);
    x=p.x; y=p.y;
    paint();
}
byId('fit').onclick=fit;
byId('top').onclick=()=>face(1);
byId('bottom').onclick=()=>face(-1);
byId('plus').onclick=()=>zoom(1.5);
byId('minus').onclick=()=>zoom(1/1.5);
for(const control of [...toggles,overlay]) control.onchange=paint;
for(const p of points) p.button.onclick=()=>select(p);
function clearMarker(){
    if(chosen) chosen.button.setAttribute('aria-pressed',false);
    chosen=null;
    paint();
}
function pan(key){
    x-=side*30*(Number(key==='ArrowRight')-Number(key==='ArrowLeft'))/scale;
    y+=30*(Number(key==='ArrowDown')-Number(key==='ArrowUp'))/scale;
    paint();
}
byId('clear').onclick=clearMarker;
for(const button of document.querySelectorAll('[data-pan]')) button.onclick=()=>pan(button.dataset.pan);
window.onkeydown=e=>{
    if(e.ctrlKey||e.metaKey||e.altKey||e.isComposing||e.target.isContentEditable||
       e.target.matches?.('input,select,textarea')) return;
    const key=e.key;
    if(key.toLowerCase()==='f'||key==='0') fit();
    else if(key==='Escape') clearMarker();
    else if(e.target!==canvas) return;
    else if(['ArrowLeft','ArrowRight','ArrowUp','ArrowDown'].includes(key)) pan(key);
    else if(key==='+'||key==='=') zoom(1.5);
    else if(key==='-') zoom(1/1.5);
    else return;
    e.preventDefault();
};
canvas.onwheel=e=>{
    e.preventDefault();
    zoom(e.deltaY<0?1.25:.8,e.offsetX,e.offsetY);
};
canvas.onpointerdown=e=>{
    canvas.setPointerCapture(e.pointerId);
    drag={u:e.offsetX,v:e.offsetY,x,y};
};
canvas.onpointermove=e=>{
    if(drag){
        x=drag.x-side*(e.offsetX-drag.u)/scale;
        y=drag.y+(e.offsetY-drag.v)/scale;
        paint();
    }
    byId('cursor').textContent=mm(...plot(e.offsetX,e.offsetY));
};
canvas.onpointerup=e=>{
    if(drag && Math.hypot(e.offsetX-drag.u,e.offsetY-drag.v)<4 && overlay.checked){
        const p=points.find(q=>Math.hypot(sx(q.x)-e.offsetX,sy(q.y)-e.offsetY)<10);
        if(p){select(p);p.button.scrollIntoView({block:'nearest'})}
    }
    drag=null;
};
canvas.onpointercancel=()=>{drag=null};
new ResizeObserver(resize).observe(canvas);
resize();
</script></html>
)VIEW";
}  // namespace

void detail::check_drill_commands(std::string_view source, InputBudget& budget) {
    check_commands(source, true, budget);
}

void detail::check_plot_commands(std::string_view source, InputBudget& budget) {
    check_commands(source, false, budget);
}

GerberView inspect_gerber_html(const fs::path& input, const fs::path& audit) {
    GerberView view;
    const auto files = load(input, audit, view);
    Manifest manifest;
    manifest.check(files);
    InputBudget budget{max_total, max_files, 1000000};
    std::ostringstream labels, geometry;
    Box bounds;
    unsigned accepted = 0;
    for (const auto& [name, data] : files) {
        if (manifest.excluded.contains(name)) continue;
        try {
            const auto layer = plot(name, data, manifest.declarations[name], budget);
            labels << "<label style=\"--ink:" << layer.color << "\"><input type=\"checkbox\""
                   << (layer.visible ? " checked" : "") << ">" << escape(layer.label)
                   << "<small>" << escape(name) << (layer.bounds.empty() ? " (empty)" : "") << "</small></label>\n";
            geometry << '[' << layer.data.view() << "],\n";
            bounds.add(layer.bounds);
            ++accepted;
        } catch (const std::exception& e) {
            manifest.reject(name, e.what());
        }
    }
    if (bounds.empty()) {
        manifest.reject("Plot", "No geometry");
        bounds = {0,0,1000,1000};
    }
    std::string audit_list;
    if (!audit.empty()) view.inputs.push_back(audit);
    try {
        audit_list = markers(audit);
    } catch (const std::exception& e) {
        manifest.reject(audit.filename().string(), e.what());
    }
    view.partial = !manifest.rejected.view().empty();
    std::ostringstream page;
    page.imbue(std::locale::classic());
    page << head << "<div id=\"banner\" class=\"" << (view.partial ? "bad\" role=\"alert\">PARTIAL · See rejected inputs" :
        "ok\" role=\"status\">Plot files only") << " · " << accepted << " accepted layers · No completeness check</div>"
         << controls;
    if (view.partial) page << "<div class=\"bad\"><strong>Rejected inputs</strong><ul>"
                           << manifest.rejected.view() << "</ul></div>";
    page << labels.view() << "<ul>" << manifest.notes.view() << "</ul><h2>Audit</h2><div id=\"issues\">"
         << audit_list << "</div></aside><section><canvas id=\"board\" tabindex=\"0\" "
         << "aria-label=\"Gerber plot. Arrows pan, plus and minus zoom, F or 0 fits, Escape clears the marker.\">"
         << "</canvas><div id=\"status\" aria-live=\"polite\"></div></section></main>"
         << "<script>\nconst bounds=[" << std::setprecision(15) << bounds.x0 << ',' << bounds.y0 << ','
         << bounds.x1 << ',' << bounds.y1 << "], layers=[\n" << geometry.view() << ']' << script;
    view.html = std::move(page).str();
    return view;
}
}  // namespace kr
