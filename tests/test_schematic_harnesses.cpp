// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/schematic_harnesses.hpp"

#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;

const std::string schema = R"({"schema_version":1,"bundles":{
  "SPI_Bus":[
    {"id":"clk","name":"SCK","width":1,"direction":"out","electrical_type":"clock"},
    {"id":"tx","name":"MOSI","width":1,"direction":"out","electrical_type":"logic"},
    {"id":"rx","name":"MISO","width":1,"direction":"in","electrical_type":"logic"},
    {"id":"cs","name":"CS_N","width":1,"direction":"out","electrical_type":"logic"}],
  "Sensor_Port":[
    {"id":"spi","name":"SPI","bundle":"SPI_Bus"},
    {"id":"v","name":"PWR_3V3","width":1,"direction":"out","electrical_type":"power"},
    {"id":"g","name":"GND","width":1,"direction":"passive","electrical_type":"return"}],
  "USB_Diff":[
    {"id":"p","name":"DP","width":1,"direction":"inout","electrical_type":"diff+","pair":"n","net_class":"${CLASS}"},
    {"id":"n","name":"DN","width":1,"direction":"inout","electrical_type":"diff-","pair":"p","net_class":"${CLASS}"}],
  "I2S":[{"id":"clk","name":"BCLK","width":1,"direction":"out","electrical_type":"clock"},
         {"id":"data","name":"SD","width":1,"direction":"out","electrical_type":"logic"}],
  "DDR":[{"id":"dq","name":"DQ","width":2,"direction":"inout","electrical_type":"logic"}],
  "Short":[{"id":"dq","name":"DQ","width":1,"direction":"inout","electrical_type":"logic"}],
  "Other":[{"id":"dq","name":"DQ","width":2,"direction":"inout","electrical_type":"analog"}]
}})";

HarnessBinding sensor(const std::string& channel, int start) {
    HarnessBinding h{"CH${N}", {"/cpu", "P" + channel, "Sensor_Port", false, {}},
                     {"/sensor/" + channel, "input", "Sensor_Port", true, {}}};
    h.parameters.instance["N"] = channel;
    h.net_names["spi.clk"] = "COMMON_CLK";
    h.first.pins["spi.clk"] = {{"U1", "1"}};
    h.second.pins["spi.clk"] = {{"J" + channel, "1"}};
    unsigned pin = 2;
    for (const auto* id : {"spi.tx", "spi.rx", "spi.cs", "v", "g"}) {
        h.first.pins[id] = {{"U1", std::to_string(start++)}};
        h.second.pins[id] = {{"J" + channel, std::to_string(pin++)}};
    }
    return h;
}

HarnessBinding memory() {
    return {"MEM", {"/cpu", "P", "DDR", false, {{"dq", {{"U1", "20"}, {"U1", "21", 1}}}}},
            {"/mem", "P", "DDR", false, {{"dq", {{"U2", "1"}, {"U2", "2", 1}}}}}};
}

HarnessBinding usb() {
    HarnessBinding h{"USB", {"/", "A", "USB_Diff", false, {{"p", {{"U1", "1"}}}, {"n", {{"U1", "2"}}}}},
                     {"/usb", "B", "USB_Diff", false, {{"n", {{"J1", "1"}}}, {"p", {{"J1", "2"}}}}}};
    h.parameters.project = {{"CLASS", "HS"}, {"LENGTH", "9000"}};
    return h;
}

std::string changed(std::string from, std::string to) {
    auto copy = schema;
    copy.replace(copy.find(from), from.size(), to);
    return copy;
}

using Nodes = std::map<std::string, std::vector<std::pair<std::string, std::string>>>;
Nodes netlist(const HarnessExpansion& expansion) {
    Nodes out;
    for (const auto& net : expansion.nets) out.emplace(net.name, net.nodes);
    return out;
}

}  // namespace

TEST_CASE("Nested sheet contracts expand to the hand netlist in either instance order", "[harnesses]") {
    const SignalHarnessResolver resolver(schema);
    const auto a = sensor("1", 2), b = sensor("2", 7);
    const HarnessBinding audio{"AUDIO", {"/cpu", "audio", "I2S", false,
        {{"clk", {{"U1", "12"}}}, {"data", {{"U1", "13"}}}}},
        {"/codec", "in", "I2S", true, {{"clk", {{"U3", "1"}}}, {"data", {{"U3", "2"}}}}}};
    const auto result = resolver.resolve({a, b, memory(), audio});
    const auto reverse = resolver.resolve({audio, memory(), b, a});
    const Nodes expected{
        {"COMMON_CLK", {{"J1","1"},{"J2","1"},{"U1","1"}}},
        {"CH1.SPI.MOSI", {{"J1","2"},{"U1","2"}}}, {"CH2.SPI.MOSI", {{"J2","2"},{"U1","7"}}},
        {"CH1.SPI.MISO", {{"J1","3"},{"U1","3"}}}, {"CH2.SPI.MISO", {{"J2","3"},{"U1","8"}}},
        {"CH1.SPI.CS_N", {{"J1","4"},{"U1","4"}}}, {"CH2.SPI.CS_N", {{"J2","4"},{"U1","9"}}},
        {"CH1.PWR_3V3", {{"J1","5"},{"U1","5"}}}, {"CH2.PWR_3V3", {{"J2","5"},{"U1","10"}}},
        {"CH1.GND", {{"J1","6"},{"U1","6"}}}, {"CH2.GND", {{"J2","6"},{"U1","11"}}},
        {"MEM.DQ[0]", {{"U1","20"},{"U2","1"}}}, {"MEM.DQ[1]", {{"U1","21"},{"U2","2"}}},
        {"AUDIO.BCLK", {{"U1","12"},{"U3","1"}}}, {"AUDIO.SD", {{"U1","13"},{"U3","2"}}}
    };
    CHECK(netlist(result) == expected);
    CHECK(netlist(reverse) == expected);
    CHECK(result.members == reverse.members);
    CHECK(result.pins == reverse.pins);
    CHECK(result.members.size() == 16);
    CHECK(result.pins.at({"/cpu","U1","3"}).electrical_type == "input");
    CHECK(result.pins.at({"/sensor/2","J2","5"}).electrical_type == "power_in");
    CHECK(IncrementalLiveErc::batch(result.pins).empty());
}

TEST_CASE("A bad member blocks the whole binding and identifies the instance", "[harnesses]") {
    const SignalHarnessResolver resolver(schema);
    auto h = sensor("1", 2);
    SECTION("missing return") {
        h.second.pins.erase("g");
        CHECK_THROWS_WITH(resolver.resolve({h}), ContainsSubstring("CH1 /sensor/1/input.g"));
    }
    SECTION("two outputs") {
        h.second.reverse = false;
        CHECK_THROWS_WITH(resolver.resolve({h}), ContainsSubstring("directions CH1 /sensor/1/input.spi.clk"));
    }
    SECTION("width") {
        h = memory();
        h.second.type = "Short";
        h.second.pins.at("dq").pop_back();
        CHECK_THROWS_WITH(resolver.resolve({h}), ContainsSubstring("mismatch MEM /mem/P.dq"));
    }
    SECTION("same shape, different type") {
        h = memory();
        h.second.type = "Other";
        CHECK_THROWS_WITH(resolver.resolve({h}), ContainsSubstring("mismatch MEM /mem/P.dq"));
    }
    SECTION("reversed bit indices") {
        h = memory();
        std::reverse(h.second.pins.at("dq").begin(), h.second.pins.at("dq").end());
        CHECK_THROWS_WITH(resolver.resolve({h}), ContainsSubstring("MEM /mem/P.dq[0]"));
    }
    SECTION("reusing a sheet port for different pins") {
        auto b = sensor("2", 7);
        b.first.port = h.first.port;
        CHECK_THROWS_WITH(resolver.resolve({h,b}), ContainsSubstring("Conflicting port CH2 /cpu/P1"));
    }
    SECTION("ambiguous fanout") {
        auto b = sensor("2", 7);
        b.first.pins["spi.clk"] = {{"U1", "12"}};
        CHECK_THROWS_WITH(resolver.resolve({h,b}), ContainsSubstring("Ambiguous shared net COMMON_CLK"));
    }
    SECTION("refuse ill-defined ports, aliases and pin ownership") {
        CHECK_THROWS(resolver.resolve({h,h}));
        auto bad = h;
        bad.second.pins["unexpected"] = {};
        CHECK_THROWS(resolver.resolve({bad}));
        bad = h;
        bad.first.type = "missing";
        CHECK_THROWS(resolver.resolve({bad}));
        bad = h;
        bad.second.pins["g"] = bad.second.pins.at("v");
        CHECK_THROWS(resolver.resolve({bad}));
        bad = h;
        bad.second.pins["g"] = bad.first.pins.at("g");
        CHECK_THROWS(resolver.resolve({bad}));
        bad = h;
        bad.net_names["spi.bad"] = "ALT";
        CHECK_THROWS(resolver.resolve({bad}));
    }
}

TEST_CASE("Bundle compilation rejects ambiguous or recursive schemas, including unused ones", "[harnesses]") {
    for (const auto& bad : {changed("version\":1", "version\":2"),
                            changed("\"bundle\":\"SPI_Bus\"", "\"bundle\":\"Sensor_Port\""),
                            changed("\"bundle\":\"SPI_Bus\"", "\"bundle\":\"Missing\""),
                            changed("\"tx\"", "\"clk\""), changed("\"MOSI\"", "\"SCK\""),
                            changed("\"width\":1", "\"width\":0"), changed("\"out\"", "\"side\""),
                            changed("\"pair\":\"n\"", "\"pair\":\"p\""),
                            changed("\"diff-\"", "\"diff+\""), changed("\"pair\":\"p\"", "\"bad\":\"p\"")}) {
        CHECK_THROWS_AS(SignalHarnessResolver{bad}, std::invalid_argument);
    }
}

TEST_CASE("Inherited expressions resolve in instance scope with bounded recursion", "[harnesses]") {
    SchematicParameterScope p{{{"X","root"},{"BASE","prefix-${X}"}}, {{"X","sheet"}}, {{"X","instance"}}};
    CHECK(p.expand("${BASE}/${X}/${X}") == "prefix-instance/instance/instance");
    p.instance.clear();
    CHECK(p.expand("${BASE}") == "prefix-sheet");
    p.sheet.clear();
    CHECK(p.expand("${X}") == "root");
    CHECK_THROWS_WITH(p.expand("${Y}"), ContainsSubstring("Undefined parameter Y"));
    CHECK_THROWS(p.expand("${X"));
    CHECK_THROWS(p.expand("${}"));
    p.project["LONG"] = std::string(32768, 'A');
    CHECK_THROWS(p.expand("${LONG}${LONG}x"));
    CHECK_THROWS(p.expand("${LONG}${LONG}${X}"));
    p.sheet["X"] = "${BASE}";
    CHECK_THROWS_WITH(p.expand("${X}"), ContainsSubstring("Cyclic parameter X"));
    p.instance["X"] = "OK";
    CHECK(p.expand("${BASE}") == "prefix-OK");
}

TEST_CASE("Directives lower to ordered constraints, resolving names and rejecting conflicts", "[harnesses]") {
    const SignalHarnessResolver resolver(schema);
    auto h = usb();
    h.parameters.sheet["LENGTH"] = "2000";
    h.parameters.instance["LENGTH"] = "01000";
    h.net_names["p"] = "${CLASS}_P";
    h.net_names["n"] = "${CLASS}_N";
    using enum SchematicRule;
    h.directives = {{MaxLength,"p","${LENGTH}"}, {Clearance,"n","150"}, {Impedance,"p","90"},
                    {NetClass,"n","HS"}, {DiffPair,"p","n"}};
    const std::vector<SchematicConstraint> expected{
        {NetClass,"HS_N","HS"}, {NetClass,"HS_P","HS"}, {DiffPair,"HS_P","HS_N"},
        {Clearance,"HS_N","150"}, {MaxLength,"HS_P","1000"}, {Impedance,"HS_P","90"}};
    CHECK(resolver.resolve({h}).constraints == expected);
    std::reverse(h.directives.begin(), h.directives.end());
    CHECK(resolver.resolve({h}).constraints == expected);
    for (const auto& bad : std::vector<SchematicDirective>{{DiffPair,"n","p"}, {NetClass,"p","OTHER"},
            {MaxLength,"p","1001"}, {Clearance,"q","1"}, {Clearance,"n","-1"}, {Clearance,"n","0"},
            {Clearance,"n","20x"}, {Clearance,"n","${MISSING}"}}) {
        auto broken = h;
        broken.directives.push_back(bad);
        CHECK_THROWS_AS(resolver.resolve({broken}), std::invalid_argument);
    }
    h.parameters.instance["LENGTH"] = "${UNDEFINED}";
    CHECK_THROWS_WITH(resolver.resolve({h}), ContainsSubstring("USB.p: Undefined parameter UNDEFINED"));
    auto bus = memory();
    bus.net_names["dq[1]"] = "DATA1";
    bus.directives = {{MaxLength,"dq","8000"}};
    CHECK(resolver.resolve({bus}).constraints == std::vector<SchematicConstraint>{
        {MaxLength,"DATA1","8000"}, {MaxLength,"MEM.DQ[0]","8000"}});
}

TEST_CASE("Nested differential members retain polarity after remapping", "[harnesses]") {
    const SignalHarnessResolver resolver(changed(R"("bundles":{)",
        R"("bundles":{"Nested":[{"id":"link","name":"LINK","bundle":"USB_Diff"}],)"));
    auto h = usb();
    for (auto* port : {&h.first, &h.second}) {
        port->type = "Nested";
        const auto pins = port->pins;
        port->pins = {{"link.p", pins.at("p")}, {"link.n", pins.at("n")}};
    }
    h.net_names["link.n"] = "DM";
    const auto expansion = resolver.resolve({h});
    CHECK(expansion.constraints.back() == SchematicConstraint{SchematicRule::DiffPair,"USB.LINK.DP","DM"});
    h.net_names["link.p"] = "DM";
    CHECK_THROWS(resolver.resolve({h}));
}

TEST_CASE("Live ERC invalidates old and new neighborhoods with exact batch parity", "[harnesses]") {
    auto pins = SignalHarnessResolver(schema).resolve({sensor("1", 2), memory()}).pins;
    const ErcPinId driver{"/cpu","U1","1"}, receiver{"/sensor/1","J1","1"};
    const ErcPinId rail{"/cpu","U1","5"}, load{"/sensor/1","J1","5"};
    const ErcPinId loose{"/spare","U7","1"};
    const auto clock = pins.at(driver), sink = pins.at(receiver);
    IncrementalLiveErc live(pins);
    using Findings = IncrementalLiveErc::Findings;
    using enum LiveErcIssue;
    REQUIRE(live.findings().empty());
    const auto edit = [&](const IncrementalLiveErc::Delta& delta) {
        for (const auto& [id, change] : delta) {
            if (change) pins[id] = *change;
            else pins.erase(id);
        }
        CHECK(live.apply(delta) == IncrementalLiveErc::batch(pins));
    };
    edit({{receiver,clock}});
    CHECK(live.findings() == Findings{{OutputConflict,driver,"COMMON_CLK","spi.clk"},
                                      {OutputConflict,receiver,"COMMON_CLK","spi.clk"}});
    CHECK(live.checked_nets() == std::set<std::string>{"COMMON_CLK"});
    CHECK(live.checked_sheets() == std::set<std::string>{"/cpu","/sensor/1"});
    edit({{receiver,sink}, {driver,std::nullopt}});
    CHECK(live.findings() == Findings{{UndrivenInput,receiver,"COMMON_CLK","spi.clk"}});
    edit({{rail,std::nullopt}, {loose,ErcPin{"","passive"}}});
    CHECK(live.checked_nets() == std::set<std::string>{"CH1.PWR_3V3"});
    CHECK(live.findings() == Findings{{UndrivenInput,receiver,"COMMON_CLK","spi.clk"},
        {FloatingPower,load,"CH1.PWR_3V3","v"}, {UnconnectedPin,loose,"",""}});
    edit({{loose,ErcPin{"","passive",true}}, {rail,ErcPin{"CH1.PWR_3V3","power_out"}}, {driver,clock}});
    CHECK(live.findings().empty());
    auto wrong = sink;
    wrong.signal_type = "analog";
    edit({{receiver,wrong}});
    CHECK(live.findings() == Findings{{HarnessMismatch,driver,"COMMON_CLK","spi.clk"},
                                     {HarnessMismatch,receiver,"COMMON_CLK","spi.clk"}});
    wrong = sink;
    wrong.net = "MEM.DQ[1]";
    edit({{receiver,wrong}});
    CHECK(live.checked_nets() == std::set<std::string>{"COMMON_CLK","MEM.DQ[1]"});
    CHECK(live.findings().size() == 3);
    edit({{receiver,sink}, {loose,std::nullopt}});
    CHECK(live.findings().empty());
    edit({{receiver,sink}, {loose,std::nullopt}});
    CHECK(live.checked_nets().empty());
    CHECK(live.checked_sheets().empty());
    edit({{driver,std::nullopt}, {receiver,std::nullopt}});
    CHECK(live.findings().empty());
}

TEST_CASE("Batch and live ERC agree through repeated additions, moves and deletions", "[harnesses]") {
    ErcPins pins;
    IncrementalLiveErc live(pins);
    const std::vector<std::optional<ErcPin>> states{
        std::nullopt, ErcPin{"","no_connect"}, ErcPin{"","input"}, ErcPin{"","input",true},
        ErcPin{"A","output"}, ErcPin{"B","output"}, ErcPin{"A","power_in"}, ErcPin{"A","power_out"},
        ErcPin{"A","tri_state"}, ErcPin{"A","input",false,"x","logic"},
        ErcPin{"A","output",false,"x","logic",2}, ErcPin{"A","input",false,"y","logic"}
    };
    for (const auto& a : states) {
        for (const auto& b : states) {
            for (const auto& c : states) {
                const IncrementalLiveErc::Delta delta{{{"/a","U1","1"},a}, {{"/b","U2","1"},b}, {{"/a","U1","2"},c}};
                pins.clear();
                for (const auto& [id, pin] : delta)
                    if (pin) pins.emplace(id, *pin);
                REQUIRE(live.apply(delta) == IncrementalLiveErc::batch(pins));
            }
        }
    }
}

namespace {
const std::string board = R"((kicad_pcb (version 20260101) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (variants (variant (name "A")) (variant (name "B")))
  (footprint "Lib:R" (layer "F.Cu") (at 10 5) (uuid "fp1") (path "/io/r")
    (property "Reference" "R1") (property "Value" "10k") (property "MPN" "BASE")
    (variant (name "A") (dnp yes))
    (variant (name "B") (dnp no) (field (name "Value") (value "22k"))
      (field (name "MPN") (value "B&<2\"")))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")))
  (footprint "Lib:R" (layer "F.Cu") (at 20 5) (uuid "fp2") (path "/io/s")
    (property "Reference" "R2") (property "Value" "10k") (property "MPN" "BASE")
    (variant (name "B") (dnp yes))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")))
))";

SchematicSheetSpec sheet() {
    SchematicSheetSpec s;
    SchematicSymbol r;
    r.lib_id = "Device:R";
    r.uuid = "r";
    r.reference = "R1";
    r.value = "10k";
    r.x_mm = 50;
    r.y_mm = 30;
    SchematicProperty mpn;
    mpn.key = "MPN";
    mpn.value = "BASE";
    r.extra_properties.push_back(mpn);
    s.symbols.push_back(r);
    r.uuid = "s";
    r.reference = "R2";
    r.x_mm = 70;
    s.symbols.push_back(r);
    return s;
}
}  // namespace

TEST_CASE("Live ERC accepts extracted KiCad pins and explicit editor no-connects", "[harnesses]") {
    SchematicProjectSpec project;
    project.root_sheet = sheet();
    const auto file = generate_schematic_project(project).at(0);
    auto netlist = extract_schematic_netlist_memory(file.relative_path, {{file.relative_path, file.content}});
    const ErcPinId marked{"/", "R1", "1"};
    const auto pins = IncrementalLiveErc::from_netlist(netlist, {marked});
    REQUIRE(pins.size() == 4);
    CHECK(pins.at(marked).no_connect);
    CHECK(IncrementalLiveErc(pins).findings().size() == 3);
    auto duplicate = netlist.components.at(0);
    duplicate.pins.at(0).net_name = "other";
    netlist.components.push_back(duplicate);
    CHECK_THROWS_AS(IncrementalLiveErc::from_netlist(netlist), std::invalid_argument);
}

TEST_CASE("Variant overlays use audited BOM decisions and leave the source bytes intact", "[harnesses]") {
    const auto pcb = read_kicad_pcb(board);
    SchematicProjectSpec project;
    project.root_sheet = sheet();
    const auto before = generate_schematic_project(project).at(0).content;
    for (const std::string name : {"A", "B"}) {
        AssemblyVariantOptions opt;
        opt.project_json = R"({"schematic":{"variants":["A","B"]}})";
        opt.variant = name;
        opt.exclude_dnp = true;
        opt.bom_csv = std::string("Refs,Value,Footprint,Qty,DNP,MPN\n") +
            (name == "A" ? "R2,10k,Lib:R,1,,BASE\n" : "R1,22k,Lib:R,1,,\"B&<2\"\"\"\n");
        const auto report = audit_assembly_variant(pcb, opt);
        REQUIRE(report.findings.empty());
        const auto view = VariantSchematicRenderer::render(project.root_sheet, report, "/io");
        REQUIRE(view.overlay.strokes.size() == 2);
        CHECK(view.overlay.strokes[0].points[0].x == (name == "A" ? 47 : 67));
        CHECK(view.overlay.strokes[0].points[0].y == 33);
        CHECK(view.overlay.strokes[1].points[0].y == 27);
        CHECK(view.overlay.texts.back().value == "DNP");
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& symbol = view.sheet.symbols.at(i);
            const auto& part = report.parts.at(i);
            CHECK(symbol.dnp == part.dnp);
            CHECK(symbol.in_bom == part.in_bom);
            CHECK(symbol.value == part.value);
            CHECK(symbol.extra_properties.at(0).value == part.mpn);
            CHECK((view.svg.find("DNP/" + symbol.reference) != std::string::npos) == part.dnp);
        }
        CHECK(view.pdf.starts_with("%PDF-1.4"));
        CHECK(view.pdf.ends_with("%%EOF\n"));
        const auto cross = name == "A" ? "47.000000 33.000000 m 53.000000 27.000000 l S" :
                                          "67.000000 33.000000 m 73.000000 27.000000 l S";
        CHECK(view.pdf.find(cross) != std::string::npos);
        if (name == "B") {
            CHECK(view.svg.find("22k B&amp;&lt;2&quot;") != std::string::npos);
            CHECK(view.pdf.find("0 0.43 0.44 RG") != std::string::npos);
        }
        const auto repeat = VariantSchematicRenderer::render(project.root_sheet, report, "/io");
        CHECK(repeat.svg == view.svg);
        CHECK(repeat.pdf == view.pdf);
        CHECK(generate_schematic_project(project).at(0).content == before);
    }
}

TEST_CASE("Projection disambiguates repeated references by path and refuses unresolved symbols", "[harnesses]") {
    auto base = sheet();
    AssemblyVariantOptions options;
    options.project_json = "{}";
    auto report = audit_assembly_variant(read_kicad_pcb(board), options);
    const auto same = VariantSchematicRenderer::render(base, report, "/io");
    CHECK(same.overlay.strokes.empty());
    CHECK(same.overlay.texts.empty());
    CHECK_THROWS(VariantSchematicRenderer::render(base, report, "/other"));
    CHECK_THROWS(VariantSchematicRenderer::render(base, report, "/io", 0, 123));
    auto unsupported = report;
    unsupported.parts.at(0).value = "${NO_VALUE}";
    CHECK_THROWS(VariantSchematicRenderer::render(base, unsupported, "/io"));
    auto repeated = report.parts.at(0);
    repeated.path = "/other/r";
    repeated.dnp = true;
    report.parts.push_back(repeated);
    base.symbols[1].on_board = false;
    base.symbols[0].extra_properties.clear();
    auto view = VariantSchematicRenderer::render(base, report, "/other");
    CHECK(view.sheet.symbols[0].dnp);
    CHECK(view.sheet.symbols[0].extra_properties.at(0).value == "BASE");
    base.symbols[0].uuid.clear();
    CHECK_THROWS(VariantSchematicRenderer::render(base, report));
    report.parts.pop_back();
    CHECK_FALSE(VariantSchematicRenderer::render(base, report).sheet.symbols[0].dnp);
    report.parts.push_back(report.parts.at(0));
    CHECK_THROWS(VariantSchematicRenderer::render(base, report));
    CHECK_THROWS(VariantSchematicRenderer::render(base, {}));
}
