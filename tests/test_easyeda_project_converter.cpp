// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "../fuzz/project_archive.hpp"
#include "kr/easyeda_project_converter.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"
#include <catch2/catch_test_macros.hpp>
#include <fstream>

namespace {
using Str = std::string;
using Files = std::map<Str, Str>;
using kr::convert_easyeda_project;
namespace fs = std::filesystem;

const Str board = R"({"head":{"docType":"3","x":0,"y":0},"layers":["1~Top","2~Bottom","10~Outline"],
"DRCRULE":{"unit":"mm","trackWidth":0.25,"clearance":0.19,"viaDiameter":0.7,"viaHoleDiameter":0.35,"future":1},
"shape":["TRACK~0.4~10~~0 0 100 0 100 80 0 80 0 0~edge~0",
"LIB~10~20~package`Header`designator`J1`value`Input~0~~a~~~0#@$TEXT~P~10~20~0.5~0~~3~~4~J1#@$PAD~OVAL~10~20~10~6~11~SIG~1~1~~0~p~6~~Y~0",
"LIB~70~20~package`Chip`designator`U1`value`Out~90~~b~~~0#@$PAD~RECT~70~20~4~4~2~SIG~1~0~~90~q~0~~Y~0",
"HOLE~50~50~2~h~0","TRACK~1~1~SIG~10 20 40 20~track~1",
"ARC~1~1~SIG~M 40 20 A 10 10 0 0 0 50 10~~arc~0",
"VIA~50~10~4~SIG~1~v~1","TRACK~1~3~~10 30 20 30~s~0",
"TEXT~L~20~44~0.4~0~~4~~4~TEST","CUSTOM~1~2",
"COPPERAREA~1~2~SIG~M 5 5 L 90 5 L 90 70 L 5 70 Z~1~solid~z~spoke~no~~0"]})";
const Str first = R"({"head":{"docType":"1"},"shape":[
"LIB~0~0~name`J1`package`Header#@$T~P~0~0~0~~~~~comment~~~J1~1#@$T~N~0~0~0~~~~~comment~~~Input~1#@$R~2~3#@$P~show~4~1~10~20~0^^10~20^^M 10 20^^1~0~0~0~IN^^1~0~0~0~1",
"W~10 20 20 20 30 20","J~20~20","N~30~20~0~SIG","T~note"]})";
const Str second = R"({"head":{"docType":"1"},"shape":[
"LIB~0~0~name`U1`package`Chip`value`Out#@$P~show~2~1~10~20~0","F~port~SIG~10~20~0^^10~20^^SIG~1"]})";
Files docs() { return {{"input.json", first}, {"output.json", second}, {"pcb.json", board}}; }

Str change(Str s, const Str& from, const Str& to) {
    s.replace(s.find(from), from.size(), to);
    return s;
}

// Combine the stored fixtures, rebasing each central directory entry.
Str zip(const Files& files) {
    Str out, dir;
    auto put = [](Str& dest, size_t n, int count) {
        while (count--) {
            dest += static_cast<char>(n & 255);
            n >>= 8;
        }
    };
    for (auto& [key, data] : files) {
        auto single = krtest::project_archive(key, data);
        auto offset = 30 + key.size() + data.size();
        dir += single.substr(offset, 42);
        put(dir, out.size(), 4);
        dir += key;
        out += single.substr(0, offset);
    }
    auto end = out.size();
    out += dir + "PK\005\006";
    put(out, 0, 4);
    put(out, files.size(), 2);
    put(out, files.size(), 2);
    put(out, dir.size(), 4);
    put(out, end, 4);
    put(out, 0, 2);
    return out;
}
const Str pcb = R"(["DOCTYPE","PCB","1.6"]
["LAYER",1,"TOP","Top",1]
["LAYER",2,"BOTTOM","Bottom",1]
["LAYER",3,"TOP_SILK","Silk",1]
["LAYER",11,"OUTLINE","Outline",1]
["LAYER",12,"MULTI","All",1]
["LAYER",15,"SIGNAL","Inner",1]
["LAYER",16,"PLANE","Ground",1]
["NET","SIG"]
["COMPONENT","c1",0,1,10,10,90,{},1]
["COMPONENT","c2",0,2,30,10,0,{},0]
["ATTR","a1",0,"c1",1,"Designator","J1"]
["ATTR","a2",0,"c1",1,"Footprint","land"]
["ATTR","a3",0,"c2",1,"Designator","U1"]
["ATTR","a4",0,"c2",1,"Footprint","land"]
["PAD_NET","c1","1","SIG","p"]
["PAD_NET","c2","1","SIG"]
["LINE","line",0,"SIG",15,9,12,10,12,0.5,0]
["ARC","bend",0,"SIG",1,10,12,14,12,180,0.5,1]
["LINE","silk",0,"",3,1,2,10,2,0.5,0]
["STRING","text",0,3,2,2,"Hello","",4,0.5]
["VIA","v",0,"SIG",0,12,12,1,2]
["POLY","edge",0,"",11,0,[0,0,"L",40,0,40,30,0,30],0]
["POUR","pour",0,"SIG",16,1,"signal",1,[[1,1,"L",39,1,39,29,1,29]],["SOLID",0],1,0]
["RULE","x",1])";
const Str sch = R"(["HEAD",{}]
["COMPONENT","c","part",10,20,0,0,{},0]
["ATTR","a","c","Device","dev"]
["ATTR","b","c","Designator","J1"]
["ATTR","d","c","Value","Input"]
["WIRE","w",[[10,20,20,20]],"style"]
["ATTR","net","w","NET","SIG"]
["RECT","rect",1,2,3,4])";
Files pro() {
    return {{"PCB/main.epcb", pcb},
            {"FOOTPRINT/land.efoo", R"(["DOCTYPE","FOOTPRINT","1.6"]
["PAD","p",0,"",12,"1",2,1,0,["ROUND",1,2],["ROUND",3,4],[],0,0,0,1]
["PAD","aux",0,"",1,"",0,0,0,null,["RECT",1,1]])"},
            {"SYMBOL/contact.esym", R"(["HEAD",{"originX":1,"originY":2}]
["PART","part"]
["RECT","body",0,0,1,1]
["PIN","p",0,0,1,2,5,0,0,0]
["ATTR","a","p","Pin Number","1"]
["ATTR","b","p","Pin Name","Signal"]
["ATTR","c","p","Pin Type","passive"])"},
            {"project.json", R"({"schematics":{"group":{"sheets":[{"id":1,"name":"Input","uuid":"one"}]}},
"devices":{"dev":{"attributes":{"Symbol":"contact","Footprint":"land"}}}})"},
            {"SHEET/group/1.esch", sch},
            {"SHEET/group/2.esch", change(sch, "J1", "U1")}};
}

void verify(const Files& input) {
    auto result = convert_easyeda_project(input, "demo");
    auto& f = result.files;
    auto& r = result.report;
    INFO(r.json());
    CHECK(r.isomorphic);
    CHECK(r.source_pins.size() == 2);
    CHECK(r.source_pins == r.emitted_pins);
    CHECK(r.pcb_pads.at({"U1", "1"}) == "SIG");
    CHECK(f.at("demo_1.kicad_sch").find("hierarchical_label") != Str::npos);
    CHECK(kr::parse_kicad_sexpr(f.at("demo.kicad_sch")).find_all("sheet").size() == 2);
    CHECK(kr::parse_kicad_sexpr(f.at("demo.kicad_sym")).find_all("symbol").size() == 2);
    CHECK(f.at("sym-lib-table").find("KIPRJMOD") != Str::npos);
    CHECK(f.at("fp-lib-table").find("KIPRJMOD") != Str::npos);
    auto b = kr::read_kicad_pcb(f.at("demo.kicad_pcb"));
    CHECK(b.arcs.size() == 1);
    CHECK(b.segments.size() == 1);
    CHECK(b.vias.size() == 1);
    CHECK(b.zones.size() == 1);
    CHECK(b.footprints.front().pads.front().drill_is_oval);
    CHECK(b.raw_text.find("(gr_text") != Str::npos);
    kr::detail::JsonValue obj;
    Str err;
    CHECK(kr::detail::StrictJsonParser(f.at("conversion_report.json")).parse(obj, err));
    CHECK_FALSE(r.losses.empty());
    auto again = convert_easyeda_project(input, "demo");
    for (auto& [path, data] : f) CHECK(kr::input_sha256(data) == kr::input_sha256(again.files.at(path)));
}
} // namespace

TEST_CASE("Standard multi-sheet source and physical board round trip", "[easyeda_project]") {
    verify(docs());
    auto output = convert_easyeda_project(docs(), "demo");
    CHECK(output.files.at("demo.kicad_pro").find("0.19") != Str::npos);
    CHECK(output.files.contains("demo.pretty/Header_J1.kicad_mod"));
    auto m = docs();
    m["pcb.json"] = change(m["pcb.json"], "SIG~1", "BAD~1");
    auto report = convert_easyeda_project(m, "demo").report;
    CHECK(report.json().find("Net mismatch") != Str::npos);
    m.erase("output.json");
    auto single = convert_easyeda_project(m, "demo");
    CHECK(kr::PinNetIsomorphismChecker::extract(single.files.at("demo.kicad_sch")) ==
          single.report.source_pins);
}

TEST_CASE("Pro archive links native symbol definitions, slots and four copper layers", "[easyeda_project]") {
    Files data{{"demo.epro", zip(pro())}};
    verify(data);
    auto out = convert_easyeda_project(data, "demo");
    INFO(out.report.json());
    CHECK(out.report.mismatches.empty());
    CHECK(out.files.at("demo.kicad_pcb").find("In2.Cu") != Str::npos);
    CHECK(out.files.at("demo.pretty/land_U1.kicad_mod").find("(net ") == Str::npos);
    CHECK(out.files.at("demo.kicad_sym").find("Signal") != Str::npos);
}

TEST_CASE("Archives and schematics fail closed", "[easyeda_project]") {
    for (auto path : {"../file", "/absolute", "C:\\file", "a/../b", "a\\b"}) {
        auto data = pro();
        data[path] = "x";
        CHECK_THROWS(convert_easyeda_project({{"bad.epro", zip(data)}}, "demo"));
    }
    auto p = pro();
    p["project.json"] = R"({"url":"https:\u002f\u002fexample.invalid"})";
    CHECK_THROWS(convert_easyeda_project({{"bad.epro", zip(p)}}, "demo"));
    CHECK_THROWS(convert_easyeda_project({{"bad.epro", "PK"}}, "demo"));
    CHECK_THROWS(convert_easyeda_project(docs(), "../demo"));
    auto m = docs();
    for (auto s :
         {"{", R"({"url":"https://example.invalid"})", R"({"head":{"docType":1},"shape":["BUS~x"]})"}) {
        m["input.json"] = s;
        CHECK_THROWS(convert_easyeda_project(m, "demo"));
    }
    m = docs();
    m["input.json"] = change(m["input.json"], "T~note", "N~10~20~0~OTHER");
    CHECK_THROWS(convert_easyeda_project(m, "demo"));
    m["input.json"] = m["output.json"];
    CHECK_THROWS(convert_easyeda_project(m, "demo"));
}

TEST_CASE("Directory conversion publishes only a complete fresh project", "[easyeda_project]") {
    auto path = fs::temp_directory_path() /
                ("easyeda-" + kr::input_sha256(fs::current_path().string()).substr(0, 16));
    REQUIRE(fs::create_directory(path));
    struct Cleanup {
        fs::path p;
        ~Cleanup() { fs::remove_all(p); }
    } cleanup{path};
    for (auto& [name, data] : docs()) std::ofstream(path / name) << data;
    auto result = kr::convert_easyeda_project_files({path}, path / "new", "demo");
    CHECK(result.isomorphic);
    CHECK(fs::exists(path / "new/demo.kicad_pro"));
    CHECK_THROWS(kr::convert_easyeda_project_files({path}, path / "new", "demo"));
    CHECK_THROWS(kr::convert_easyeda_project_files({path / "unknown"}, path / "bad", "demo"));
    CHECK_FALSE(fs::exists(path / "bad"));
}

TEST_CASE("Standard sheet envelopes, isolated contacts and anonymous nets", "[easyeda_project]") {
    Files sources{{"board.json", board},
                  {"sheets.json", "{\"schematics\":[{\"title\":\"Contacts\",\"dataStr\":" + first +
                                      "},{\"title\":\"Device\",\"dataStr\":" + second + "}]}"}};
    auto project = convert_easyeda_project(sources, "demo");
    INFO(project.report.json());
    CHECK(project.report.mismatches.empty());
    CHECK(project.files.at("demo.kicad_sch").find("Contacts") != Str::npos);
    auto input = docs();
    input["input.json"] =
        change(first, "N~30~20~0~SIG", "LIB~0~0~name`J2#@$P~show~4~1~30~20~0#@$P~show~4~2~0~0~0\",\"O~0~0");
    auto out = convert_easyeda_project(input, "demo");
    CHECK(out.report.source_pins.at({"J2", "2"}).empty());
    CHECK(out.report.source_pins.at({"J1", "1"}) == out.report.source_pins.at({"J2", "1"}));
    CHECK_FALSE(out.report.mismatches.empty());
    input["pcb.json"] = change(board, "TRACK~1~1~SIG", "TRACK~bad~1~SIG");
    CHECK_THROWS(convert_easyeda_project(input, "demo"));
}

TEST_CASE("Pro record profile matches flat connectivity across pages", "[easyeda_project]") {
    auto data = pro();
    data["SHEET/group/2.esch"] = R"(["HEAD","SCH"]
["COMPONENT","U1","Output"]
["ATTR","U1","Value","Out"]
["PIN","U1","1","Signal","passive",1,2]
["WIRE",1,2,5,2]
["JUNCTION",3,2]
["NETLABEL","SIG",5,2])";
    auto result = convert_easyeda_project({{"design.epro", zip(data)}}, "demo");
    CHECK(result.report.emitted_pins == result.report.pcb_pads);
    data["SHEET/group/2.esch"] += R"(
["COMPONENT","U2","Other"]
["PIN","U2","1","Signal","passive",1,2])";
    auto missing = convert_easyeda_project({{"design.epro", zip(data)}}, "demo");
    CHECK(missing.report.json().find("Missing footprint U2") != Str::npos);
}

TEST_CASE("Pro slot, oval and rectangular contour variants", "[easyeda_project]") {
    auto data = pro();
    auto& land = data["FOOTPRINT/land.efoo"];
    land = change(land, R"(["ROUND",1,2],["ROUND",3,4])", R"(["SLOT",1,2],["OVAL",3,4])");
    data["PCB/main.epcb"] = change(pcb, R"([0,0,"L",40,0,40,30,0,30])", R"(["R",0,0,40,30,0])");
    auto result = convert_easyeda_project({{"four.epro", zip(data)}}, "test");
    auto parsed = kr::read_kicad_pcb(result.files.at("test.kicad_pcb"));
    CHECK(parsed.footprints.at(0).pads.at(0).drill_is_oval);
    CHECK(parsed.footprints.at(1).pads.at(0).pad_shape == "oval");
    CHECK(result.report.mismatches.empty());
    land = change(land, "SLOT", "UNSUPPORTED");
    CHECK_THROWS(convert_easyeda_project({{"four.epro", zip(data)}}, "test"));
}

TEST_CASE("Pro missing manifest sheet and Standard region handling", "[easyeda_project]") {
    auto data = pro();
    data.erase("SHEET/group/1.esch");
    CHECK_THROWS(convert_easyeda_project({{"four.epro", zip(data)}}, "test"));
    auto source = docs();
    source["pcb.json"] =
        change(board, "CUSTOM~1~2", R"(SOLIDREGION~11~~M 5 5 L 10 5 L 10 10 L 5 10 Z~keepout~ko~0",
"SOLIDREGION~2~~M 15 15 L 20 15 L 20 20 L 15 20 Z~cutout~cut~0)");
    source["input.json"] = change(first, "N~30~20~0~SIG", "N~30~20~0~#0000FF~SIG");
    auto result = convert_easyeda_project(source, "test");
    CHECK(result.report.mismatches.empty());
    CHECK(result.files.at("test.kicad_pcb").find("(keepout") != Str::npos);
}
