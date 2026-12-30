// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/external_schematic_import.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"
#include <catch2/catch_test_macros.hpp>
#include <stdexcept>

namespace {
using Importer = kr::ExternalSchematicImporter;
using Checker = kr::PinNetIsomorphismChecker;
using Str = std::string;

const Str xml = R"(<?xml version="1.0"?>
<document version="7"><drawing><schematic>
<libraries><library name="Parts"><symbols>
<symbol name="Contact"><pin name="A" direction="pas"/><bezier/></symbol>
</symbols><devicesets><deviceset name="Block">
<gates><gate name="G" symbol="Contact"/></gates>
<devices><device name=""><connects><connect gate="G" pin="A" pad="1"/></connects></device></devices>
</deviceset></devicesets></library></libraries>
<parts><part name="J1" library="Parts" deviceset="Block"/><part name="J2" library="Parts" deviceset="Block"/></parts>
<sheets><sheet><instances><instance part="J1" gate="G" rot="R90" x="1" y="1"/>
<instance part="J2" gate="G" x="2" y="1"/></instances>
<nets><net name="SIG"><segment><wire x1="1" y1="1" x2="2" y2="1"/>
<pinref part="J1" gate="G" pin="A"/><label x="1" y="1"/>
<pinref part="J2" gate="G" pin="A"/></segment></net></nets>
</sheet><sheet><!-- second --></sheet></sheets></schematic></drawing></document>)";

const Str json = R"(["HEAD","SCH"]
["COMPONENT","J1","Contact"]
["COMPONENT","J2","Contact"]
["PIN","J1","1","A","passive",0,0]
["PIN","J2",1,"B","passive",20,0]
["WIRE",0,0,10,0,20,0]
["JUNCTION",10,0]
["NETLABEL","SIG",5,0]
["ATTR","J1","Value","Connector"]
["ATTR","J2","Simulation","opaque"]
["BUS",10,5,20,5]
["BEZIER",1,2,3,4])";

const Str pipe_text = R"(|RECORD=1|LIBREFERENCE=Contact|
|RECORD=34|OWNERINDEX=0|TEXT=J1|
|RECORD=2|OWNERINDEX=0|DESIGNATOR=1|NAME=A|ELECTRICAL=4|LOCATION.X=-5|LOCATION.Y=0|PINLENGTH=5|
|RECORD=1|DESIGNATOR=J2|LIBREFERENCE=Contact|
|RECORD=2|OWNER=J2|DESIGNATOR=1|LOCATION.X=25|LOCATION.Y=0|PINLENGTH=5|PINCONGLOMERATE=2|
|RECORD=27|LOCATIONCOUNT=3|X1=0|Y1=0|X2=10|Y2=0|X3=20|Y3=0|
|RECORD=25|TEXT=SIG|LOCATION.X=15|LOCATION.Y=0|
|RECORD=29|LOCATION.X=10|LOCATION.Y=0|
|RECORD=41|OWNERINDEX=0|NAME=Comment|TEXT=Jack|
|RECORD=41|OWNERINDEX=0|NAME=SpiceModel|TEXT=opaque|
|RECORD=5|)";

const Str edif = R"((edif Fixture (edifVersion 2 0 0)
 (external Parts (cell Contact (cellType GENERIC)
  (view V (viewType NETLIST) (interface (port 1 (direction INOUT))))))
 (library Work (cell Top (interface) (contents
  (instance J1 (viewRef V (cellRef Contact (libraryRef Parts))))
  (instance J2 (cellRef Contact (libraryRef Parts)))
  (net SIG (joined (portRef 1 (instanceRef j1)) (portRef 1 (instanceRef J2)))))))
 (design Board (cellRef Top (libraryRef Work)))))";

Str framed(Str text) {
    Str result;
    while (!text.empty()) {
        auto n = text.find('\n');
        auto row = text.substr(0, n);
        for (unsigned shift = 0; shift < 32; shift += 8)
            result += static_cast<char>(((row.size() + 1) >> shift) & 255);
        result += row;
        result += '\0';
        if (n == Str::npos) break;
        text.erase(0, n + 1);
    }
    return result;
}

Str change(Str text, const Str& from, const Str& to) {
    text.replace(text.find(from), from.size(), to);
    return text;
}

void blocked(const Str& input) {
    REQUIRE_THROWS_AS(Importer::import_memory(input), std::invalid_argument);
}
} // namespace

TEST_CASE("Offline profiles independently recover both physical contacts", "[external_import]") {
    const kr::PinNetGraph expected{{{"J1", "1"}, "SIG"}, {{"J2", "1"}, "SIG"}};
    for (const auto& bytes : {xml, json, pipe_text, framed(pipe_text), edif}) {
        CAPTURE(bytes);
        auto a = Importer::import_memory(bytes);
        auto b = Importer::import_memory(a.source_bytes);
        CHECK(a.source_bytes == bytes);
        CHECK(a.source_pins == expected);
        CHECK(a.emitted_pins.at({"J1", "1"}) == "/SIG");
        CHECK(Checker::equivalent(expected, Checker::extract(a.schematic)));
        CHECK(a.schematic == b.schematic);
        CHECK(a.symbol_library == b.symbol_library);
        CHECK(a.fidelity_json == b.fidelity_json);
        CHECK(kr::parse_kicad_sexpr(a.symbol_library).find_all("symbol").size() == 2);
        kr::detail::JsonValue report;
        Str error;
        REQUIRE(kr::detail::StrictJsonParser(a.fidelity_json).parse(report, error));
        CHECK(report.obj_val.at("isomorphic").bool_val);
        CHECK(report.obj_val.at("pin_count").int_val == 2);
        CHECK(report.obj_val.at("losses").arr_val.size() >= 2);
    }
    auto losses = Importer::import_memory(json).fidelity_json;
    CHECK(losses.find("Simulation") != Str::npos);
    CHECK(losses.find("bus_spine") != Str::npos);
    CHECK(losses.find("BEZIER") != Str::npos);
    CHECK(Importer::import_memory(xml).fidelity_json.find("rotation") != Str::npos);
    CHECK(Importer::import_memory(pipe_text).fidelity_json.find("parameter_SpiceModel") != Str::npos);
}

TEST_CASE("Library-only documents retain pin names and types", "[external_import]") {
    auto a = Importer::import_memory(R"(<library><description>test</description>
        <devicesets><deviceset name='IC'><symbols><symbol name='Buffer'>
        <pin number='1' name='A' direction='in'/><pin number='2' name='Y' direction='out'/>
        </symbol></symbols></deviceset></devicesets></library>)");
    CHECK(a.source_pins.empty());
    CHECK(a.symbol_library.find("Buffer_1_1") != Str::npos);
    CHECK(a.symbol_library.find("pin output") != Str::npos);
    auto b = Importer::import_memory(R"(["HEAD","SYMBOL"]
["COMPONENT","Buffer","Buffer"]
["PIN","Buffer",1,"A","input",0,0])",
                                     "component.esym");
    CHECK(b.symbol_library.find("pin input") != Str::npos);
    auto c = Importer::import_memory(framed("|RECORD=1|LIBREFERENCE=Buffer|\n"
                                            "|RECORD=2|OWNERINDEX=0|DESIGNATOR=1|LOCATION.X=0|LOCATION.Y=0|"),
                                     "Buffer.SchLib");
    CHECK(c.source_pins.empty());
    CHECK(c.symbol_library.find("Buffer") != Str::npos);
}

TEST_CASE("Geometric crossings, generated names, flags and isolated pins", "[external_import]") {
    const Str crossing = R"(["HEAD","SCH"]
["COMPONENT","U1","Quad"]
["PIN","U1",1,"A","passive",0,10]
["PIN","U1",2,"B","passive",20,10]
["PIN","U1",3,"C","power_in",10,0]
["PIN","U1",4,"D","power_in",10,20]
["PIN","U1",5,"E","passive",30,30]
["WIRE",0,10,20,10]
["WIRE",10,0,10,20]
["POWER","Imported_1",10,0])";
    auto a = Importer::import_memory(crossing);
    CHECK(a.source_pins.at({"U1", "1"}) == "Imported_2");
    CHECK(a.source_pins.at({"U1", "4"}) == "Imported_1");
    CHECK(a.source_pins.at({"U1", "5"}).empty());
    CHECK(a.schematic.find("PWR_FLAG") != Str::npos);
    CHECK(a.schematic.find("no_connect") != Str::npos);
    auto b = Importer::import_memory(crossing + "\n[\"JUNCTION\",10,10]");
    CHECK(b.source_pins.at({"U1", "1"}) == "Imported_1");
    auto c = Importer::import_memory(
        change(pipe_text, "RECORD=25", "RECORD=17") +
        "\n|RECORD=2|OWNER=J1|DESIGNATOR=2|LOCATION.X=0|LOCATION.Y=-1|PINCONGLOMERATE=1|PINLENGTH=1|"
        "\n|RECORD=2|OWNER=J2|DESIGNATOR=2|LOCATION.X=0|LOCATION.Y=1|PINCONGLOMERATE=3|PINLENGTH=1|");
    CHECK(c.source_pins.at({"J2", "2"}) == "SIG");
    CHECK(c.schematic.find("PWR_FLAG") != Str::npos);
}

TEST_CASE("Pin classes are bijective even after renaming", "[external_import]") {
    kr::PinNetGraph graph{{{"J1", "1"}, "A"}, {{"J2", "1"}, "A"}, {{"J3", "1"}, "B"}, {{"J4", "1"}, ""}};
    auto target = graph;
    target[{"J3", "1"}] = "C";
    CHECK(Checker::equivalent(graph, target));
    target[{"J3", "1"}] = "A";
    CHECK_FALSE(Checker::equivalent(graph, target));
    target = graph;
    target[{"J2", "1"}] = "B";
    CHECK_FALSE(Checker::equivalent(graph, target));
    target = graph;
    target[{"J4", "1"}] = "A";
    CHECK_FALSE(Checker::equivalent(graph, target));
    target.erase({"J4", "1"});
    CHECK_FALSE(Checker::equivalent(graph, target));
    target[{"J5", "1"}] = "";
    CHECK_FALSE(Checker::equivalent(graph, target));
    auto imported = Importer::import_memory(json);
    auto split = change(imported.schematic, "(label \"SIG\"", "(label \"OTHER\"");
    CHECK_FALSE(Checker::equivalent(imported.source_pins, Checker::extract(split)));
}

TEST_CASE("No recovery across corrupt boundaries or unsupported connectivity", "[external_import]") {
    blocked("");
    blocked(Str(4194305, 'x'));
    blocked("<!DOCTYPE schematic [<!ENTITY x SYSTEM 'file:///missing'>]><schematic/>");
    blocked("<library>&x;</library>");
    blocked("<library bogus='1' bogus='2'/>");
    blocked("<library><!--");
    blocked("<library><symbols></library>");
    blocked(xml + "junk");
    Str deep;
    for (int i = 0; i < 70; ++i) deep += "<a>";
    blocked(deep);
    blocked(change(xml, "pad=\"1\"", "pad=\"1 2\""));
    blocked(change(xml, "pin=\"A\"/><label", "pin=\"Z\"/><label"));
    blocked(change(xml, "<bezier/>", "<implicit/>"));
    blocked(change(xml, "direction=\"pas\"", "visible=\"off\""));
    blocked(change(xml, "symbol=\"Contact\"", "symbol=\"Missing\""));
    blocked(change(xml, "<nets>", "<busses><bus/></busses><nets>"));
    blocked("[");
    blocked(Str(66, '['));
    blocked(json + "\n[\"PIN\",0]");
    blocked(json + "\n[\"POWER\",\"VCC\",5,0]");
    blocked(json + "\n[\"NETLABEL\",\"N\",100,100]");
    blocked(json + "\n[\"WIRE\",0,1,2,3]");
    blocked(json + "\n[\"BUS_ENTRY\",0,1]");
    blocked(json + "\n[\"JUNCTION\",1e50,1]");
    blocked(change(json, "passive", "unknown"));
    blocked(change(json, "passive", "nc"));
    blocked(change(json, "J2\",1", "J1\",1"));
    blocked(change(pipe_text, "X1=0", "X1=10000001"));
    blocked(change(pipe_text, "Y1=0", "Y1=bad"));
    blocked(pipe_text + "\n|RECORD=16|NAME=IN|");
    blocked(pipe_text + "\n|RECORD=999|");
    blocked(pipe_text + "\n|RECORD=5|record=6|");
    blocked(change(pipe_text, "NAME=A", "ISHIDDEN=T"));
    blocked(change(pipe_text, "NAME=A", "LOCATION.X_FRAC=1"));
    blocked(change(pipe_text, "OWNERINDEX=0|DESIGNATOR", "OWNERINDEX=3|DESIGNATOR"));
    auto binary = framed(pipe_text);
    blocked(binary.substr(0, binary.size() - 1));
    blocked(binary + Str(4, '\0'));
    blocked(binary + "ab");
    blocked(binary + Str(4, '\xff'));
    blocked(change(edif, "2 0 0", "2 1 0"));
    blocked(change(edif, "(direction INOUT)", "(array 2)"));
    blocked(change(edif, "(instanceRef j1)", "(instanceRef X1)"));
    blocked(change(edif, "(instanceRef j1)", "(instanceRef J2)"));
    blocked(change(edif, "(viewRef V", "(viewRef Z"));
    blocked(change(edif, "(portRef 1", "(portRef"));
    blocked(edif.substr(0, edif.size() - 1));
    blocked("()");
}

TEST_CASE("Record prefixes and physical instance pins are independently checked", "[external_import]") {
    auto sample = Importer::import_memory(xml);
    const Str dropped = change(sample.schematic, "(pin \"1\"", "(removed \"1\"");
    REQUIRE_THROWS_AS(Checker::extract(dropped), std::invalid_argument);
    for (std::size_t count : {60, 91, 124}) {
        Str first = "|RECORD=1|DESIGNATOR=J1|LIBREFERENCE=Contact|UNIQUEID=";
        first.resize(count - 2, 'Z');
        auto data = framed(first + "|\n|RECORD=2|OWNERINDEX=0|DESIGNATOR=1|LOCATION.X=0|LOCATION.Y=0|");
        CHECK(Importer::import_memory(data).format == "framed_records");
    }
    blocked(change(xml, "<gates>", "<gates><gate name='H' symbol='Contact'/>"));
    blocked(change(xml, "<connects>", "<connects><connect gate='G' pin='X' pad='2'/>"));
    blocked(change(xml, "<part name=", "<part hidden-net='GND' name="));
    blocked(change(pipe_text, "X1=0", "X4=4|X1=0"));
    blocked(change(pipe_text, "NAME=A", "HIDDENNETNAME=VCC"));
    auto grid = change(xml, "<drawing>", "<drawing><grid/>");
    grid = change(grid, "<wire x1=", "<wire layer='91' x1=");
    auto result = Importer::import_memory(grid);
    CHECK(result.fidelity_json.find("wire.layer") != Str::npos);
    CHECK(result.source_pins == sample.source_pins);
    Str many = "[\"HEAD\",\"SCH\"]";
    for (int i = 1; i <= 64; ++i) {
        Str ref = "U" + std::to_string(i);
        many += "\n[\"COMPONENT\",\"" + ref + "\",\"Test\"]\n[\"PIN\",\"" + ref + "\",1,\"A\",\"input\"," +
                std::to_string(i) + ",0]";
    }
    CHECK(Importer::import_memory(many).emitted_pins.size() == 64);
}

TEST_CASE("Every incomplete binary frame is rejected", "[external_import]") {
    const Str bytes = framed(pipe_text);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        try {
            auto result = Importer::import_memory(bytes.substr(0, i));
            // A prefix ending at a complete record may itself be a valid document.
            REQUIRE(i > 0);
            CHECK(bytes[i - 1] == '\0');
            CHECK(Checker::equivalent(result.source_pins, result.emitted_pins));
        } catch (const std::invalid_argument&) {
        }
    }
}

TEST_CASE("Multiple gates become one reference with two physical contacts", "[external_import]") {
    auto data = change(xml, "<gates>", "<gates><gate name='H' symbol='Contact'/>");
    data = change(data, "<connects>", "<connects><connect gate='H' pin='A' pad='2'/>");
    data = change(data, "<instances>",
                  "<instances><instance part='J1' gate='H'/><instance part='J2' gate='H'/>");
    data = change(data, "<nets>",
                  "<nets><net name='RET'><segment><pinref part='J1' gate='H' pin='A'/>"
                  "<pinref part='J2' gate='H' pin='A'/></segment></net>");
    auto result = Importer::import_memory(data);
    CHECK(result.source_pins.size() == 4);
    CHECK(result.source_pins.at({"J2", "2"}) == "RET");
    CHECK(result.emitted_pins.at({"J1", "2"}) == "/RET");
    CHECK(result.fidelity_json.find("gates_combined") != Str::npos);
    auto sheet = result.schematic;
    while (sheet.find("(label \"RET\"") != Str::npos)
        sheet = change(sheet, "(label \"RET\"", "(label \"SIG\"");
    CHECK_FALSE(Checker::equivalent(result.source_pins, Checker::extract(sheet)));
    blocked(change(data, "<pinref part='J1' gate='H' pin='A'/>",
                   "<bezier><pinref part='J1' gate='H' pin='A'/></bezier>"));
    blocked(change(change(data, "direction=\"pas\"", "direction=\"pwr\""),
                   "<pinref part='J1' gate='H' pin='A'/>", ""));
}

TEST_CASE("Bounded mutations fail closed or re-extract equivalent pin classes", "[external_import]") {
    for (const auto& seed : {xml, json, pipe_text, framed(pipe_text), edif}) {
        for (std::size_t pos = 0; pos < seed.size(); pos += 17) {
            auto bytes = seed;
            bytes[pos] = '\0';
            try {
                auto a = Importer::import_memory(bytes);
                CHECK(Checker::equivalent(a.source_pins, Checker::extract(a.schematic)));
                CHECK(a.source_bytes == bytes);
            } catch (const std::invalid_argument& e) {
                CHECK(Str(e.what()).starts_with("connectivity_loss_blocked"));
            }
        }
    }
}
