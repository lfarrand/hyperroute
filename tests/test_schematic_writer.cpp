// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/schematic_writer.hpp"

namespace fs = std::filesystem;

namespace {

struct ScopedTempDir {
    fs::path dir;
    explicit ScopedTempDir(const std::string& tag) {
        dir = fs::temp_directory_path() / ("hr_item400_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string read_all_text(const fs::path& p) {
    std::ifstream is(p, std::ios::binary);
    REQUIRE(is.good());
    std::ostringstream ss;
    ss << is.rdbuf();
    is.close();
    return ss.str();
}

void write_all_text(const fs::path& p, const std::string& s) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream os(p, std::ios::binary | std::ios::trunc);
    REQUIRE(os.good());
    os.write(s.data(), static_cast<std::streamsize>(s.size()));
    os.close();
}

std::string two_sheet_spec_json() {
    return R"({
  "schema_version": 1,
  "project_name": "filter_demo",
  "lib_symbols": [
    {
      "lib_id": "Custom:TestBuf",
      "ref_prefix": "U",
      "default_value": "TestBuf",
      "description": "Custom buffer symbol",
      "rectangles": [
        {"start_x_mm": -2.54, "start_y_mm": -2.54, "end_x_mm": 2.54, "end_y_mm": 2.54, "fill_type": "background"}
      ],
      "polylines": [
        {"pts_mm": [[-1.27, 0.0], [1.27, 0.0]], "stroke_width_mm": 0.254}
      ],
      "pins": [
        {"number": "1", "name": "IN", "electrical_type": "passive", "at_x_mm": -5.08, "at_y_mm": 0.0, "angle_deg": 0, "length_mm": 2.54},
        {"number": "2", "name": "OUT", "electrical_type": "passive", "at_x_mm": 5.08, "at_y_mm": 0.0, "angle_deg": 180, "length_mm": 2.54}
      ]
    }
  ],
  "root_sheet": {
    "file_name": "filter_demo.kicad_sch",
    "paper": "A4",
    "title_block": {
      "title": "Two-Sheet Filter Demo",
      "date": "2026-12-25",
      "rev": "1.0",
      "company": "HyperRoute"
    },
    "symbols": [
      {
        "lib_id": "Connector_Generic:Conn_01x04",
        "reference": "J1",
        "value": "Conn_01x04",
        "footprint": "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical",
        "x_mm": 50.8,
        "y_mm": 50.8,
        "properties": {"MPN": "HDR-1X4"}
      },
      {
        "lib_id": "Device:L",
        "reference": "L1",
        "value": "10uH",
        "footprint": "Inductor_SMD:L_0805_2012Metric",
        "x_mm": 30.48,
        "y_mm": 76.2,
        "angle_deg": 90
      },
      {
        "lib_id": "Device:D",
        "reference": "D1",
        "value": "1N4148",
        "footprint": "Diode_SMD:D_0805_2012Metric",
        "x_mm": 60.96,
        "y_mm": 76.2,
        "mirror": "y"
      },
      {
        "lib_id": "power:+3V3",
        "reference": "#PWR01",
        "value": "+3V3",
        "x_mm": 40.64,
        "y_mm": 45.72,
        "in_bom": false,
        "on_board": false
      },
      {
        "lib_id": "power:PWR_FLAG",
        "reference": "#FLG01",
        "value": "PWR_FLAG",
        "x_mm": 35.56,
        "y_mm": 45.72,
        "in_bom": false,
        "on_board": false
      },
      {
        "lib_id": "power:GND",
        "reference": "#PWR02",
        "value": "GND",
        "x_mm": 40.64,
        "y_mm": 60.96,
        "in_bom": false,
        "on_board": false
      },
      {
        "lib_id": "power:PWR_FLAG",
        "reference": "#FLG02",
        "value": "PWR_FLAG",
        "x_mm": 35.56,
        "y_mm": 60.96,
        "in_bom": false,
        "on_board": false
      }
    ],
    "wires": [
      {"x1_mm": 35.56, "y1_mm": 45.72, "x2_mm": 40.64, "y2_mm": 45.72},
      {"x1_mm": 40.64, "y1_mm": 45.72, "x2_mm": 40.64, "y2_mm": 48.26},
      {"x1_mm": 40.64, "y1_mm": 48.26, "x2_mm": 45.72, "y2_mm": 48.26},
      {"x1_mm": 45.72, "y1_mm": 50.8, "x2_mm": 38.1, "y2_mm": 50.8},
      {"x1_mm": 45.72, "y1_mm": 53.34, "x2_mm": 38.1, "y2_mm": 53.34},
      {"x1_mm": 35.56, "y1_mm": 60.96, "x2_mm": 40.64, "y2_mm": 60.96},
      {"x1_mm": 40.64, "y1_mm": 60.96, "x2_mm": 40.64, "y2_mm": 55.88},
      {"x1_mm": 40.64, "y1_mm": 55.88, "x2_mm": 45.72, "y2_mm": 55.88},
      {"x1_mm": 34.29, "y1_mm": 76.2, "x2_mm": 57.15, "y2_mm": 76.2},
      {"x1_mm": 26.67, "y1_mm": 76.2, "x2_mm": 26.67, "y2_mm": 76.2},
      {"x1_mm": 76.2, "y1_mm": 48.26, "x2_mm": 88.9, "y2_mm": 48.26},
      {"x1_mm": 119.38, "y1_mm": 48.26, "x2_mm": 132.08, "y2_mm": 48.26}
    ],
    "buses": [
      {"x1_mm": 71.12, "y1_mm": 50.8, "x2_mm": 71.12, "y2_mm": 63.5}
    ],
    "bus_entries": [
      {"x_mm": 68.58, "y_mm": 53.34, "size_x_mm": 2.54, "size_y_mm": -2.54},
      {"x_mm": 68.58, "y_mm": 60.96, "size_x_mm": 2.54, "size_y_mm": -2.54}
    ],
    "junctions": [
      {"x_mm": 40.64, "y_mm": 45.72},
      {"x_mm": 40.64, "y_mm": 60.96}
    ],
    "no_connects": [
      {"x_mm": 64.77, "y_mm": 76.2}
    ],
    "labels": [
      {"text": "BUS[0..1]", "x_mm": 71.12, "y_mm": 50.8},
      {"text": "BUS0", "x_mm": 38.1, "y_mm": 50.8},
      {"text": "BUS0", "x_mm": 76.2, "y_mm": 48.26},
      {"text": "BUS1", "x_mm": 38.1, "y_mm": 53.34},
      {"text": "FILTER_OUT", "x_mm": 132.08, "y_mm": 48.26}
    ],
    "global_labels": [
      {"text": "GLB_SYNC", "shape": "bidirectional", "x_mm": 26.67, "y_mm": 76.2}
    ],
    "sub_sheets": [
      {
        "sheetname": "filter",
        "sheetfile": "filter.kicad_sch",
        "x_mm": 88.9,
        "y_mm": 43.18,
        "width_mm": 30.48,
        "height_mm": 20.32,
        "page": "2",
        "pins": [
          {"name": "IN", "shape": "input", "x_mm": 88.9, "y_mm": 48.26, "angle_deg": 180},
          {"name": "OUT", "shape": "output", "x_mm": 119.38, "y_mm": 48.26, "angle_deg": 0}
        ]
      }
    ]
  },
  "child_sheets": [
    {
      "file_name": "filter.kicad_sch",
      "paper": "A4",
      "symbols": [
        {
          "lib_id": "Device:R",
          "reference": "R1",
          "value": "10k",
          "footprint": "Resistor_SMD:R_0805_2012Metric",
          "x_mm": 80.01,
          "y_mm": 50.8,
          "angle_deg": 90
        },
        {
          "lib_id": "Device:C",
          "reference": "C1",
          "value": "100nF",
          "footprint": "Capacitor_SMD:C_0805_2012Metric",
          "x_mm": 91.44,
          "y_mm": 60.96
        },
        {
          "lib_id": "power:GND",
          "reference": "#PWR03",
          "value": "GND",
          "x_mm": 91.44,
          "y_mm": 71.12,
          "in_bom": false,
          "on_board": false
        }
      ],
      "wires": [
        {"x1_mm": 63.5, "y1_mm": 50.8, "x2_mm": 76.2, "y2_mm": 50.8},
        {"x1_mm": 83.82, "y1_mm": 50.8, "x2_mm": 104.14, "y2_mm": 50.8},
        {"x1_mm": 91.44, "y1_mm": 50.8, "x2_mm": 91.44, "y2_mm": 57.15},
        {"x1_mm": 91.44, "y1_mm": 64.77, "x2_mm": 91.44, "y2_mm": 71.12}
      ],
      "junctions": [
        {"x_mm": 91.44, "y_mm": 50.8}
      ],
      "hierarchical_labels": [
        {"text": "IN", "shape": "input", "x_mm": 63.5, "y_mm": 50.8, "angle_deg": 180},
        {"text": "OUT", "shape": "output", "x_mm": 104.14, "y_mm": 50.8, "angle_deg": 0}
      ]
    }
  ]
})";
}

std::string make_kicad10_board_for_netlist(const kr::ExtractedSchematicNetlist& nl, bool named_nets) {
    std::ostringstream o;
    o << "(kicad_pcb\n";
    o << "\t(version " << (named_nets ? "20260206" : "20240108") << ")\n";
    o << "\t(generator \"pcbnew\")\n";
    o << "\t(generator_version \"10.0\")\n";
    o << "\t(general\n\t\t(thickness 1.6)\n\t)\n";
    o << "\t(paper \"A4\")\n";
    o << "\t(layers\n";
    o << "\t\t(0 \"F.Cu\" signal)\n";
    o << "\t\t(2 \"B.Cu\" signal)\n";
    o << "\t\t(36 \"B.SilkS\" user \"B.Silkscreen\")\n";
    o << "\t\t(37 \"F.SilkS\" user \"F.Silkscreen\")\n";
    o << "\t\t(38 \"B.Mask\" user)\n";
    o << "\t\t(39 \"F.Mask\" user)\n";
    o << "\t\t(44 \"Edge.Cuts\" user)\n";
    o << "\t\t(46 \"B.CrtYd\" user \"B.Courtyard\")\n";
    o << "\t\t(47 \"F.CrtYd\" user \"F.Courtyard\")\n";
    o << "\t\t(48 \"B.Fab\" user)\n";
    o << "\t\t(49 \"F.Fab\" user)\n";
    o << "\t)\n";
    o << "\t(setup\n\t\t(pad_to_mask_clearance 0)\n\t)\n";

    std::map<std::string, int> net_ids;
    if (!named_nets) {
        o << "\t(net 0 \"\")\n";
        int nid = 1;
        for (const auto& n : nl.nets) {
            net_ids[n.name] = nid;
            o << "\t(net " << nid << " " << kr::quote_kicad_string(n.name) << ")\n";
            ++nid;
        }
    }

    o << "\t(gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\") "
         "(uuid \"10000000-0000-4000-8000-000000000001\"))\n";

    double x = 10.0;
    for (std::size_t ci = 0; ci < nl.components.size(); ++ci) {
        const auto& c = nl.components[ci];
        o << "\t(footprint " << kr::quote_kicad_string(c.footprint.empty() ? "Resistor_SMD:R_0805_2012Metric" : c.footprint) << "\n";
        o << "\t\t(layer \"F.Cu\")\n";
        o << "\t\t(uuid " << kr::quote_kicad_string(kr::deterministic_schematic_uuid("test_pcb_fp", c.reference)) << ")\n";
        o << "\t\t(at " << x << " 12)\n";
        o << "\t\t(property \"Reference\" " << kr::quote_kicad_string(c.reference)
          << " (at 0 -2 0) (layer \"F.SilkS\") (uuid "
          << kr::quote_kicad_string(kr::deterministic_schematic_uuid("test_pcb_ref", c.reference))
          << ") (effects (font (size 1 1) (thickness 0.15))))\n";
        o << "\t\t(property \"Value\" " << kr::quote_kicad_string(c.value)
          << " (at 0 2 0) (layer \"F.Fab\") (uuid "
          << kr::quote_kicad_string(kr::deterministic_schematic_uuid("test_pcb_val", c.reference))
          << ") (effects (font (size 1 1) (thickness 0.15))))\n";
        o << "\t\t(path " << kr::quote_kicad_string(c.path) << ")\n";
        o << "\t\t(sheetname " << kr::quote_kicad_string(c.sheetname) << ")\n";
        o << "\t\t(sheetfile " << kr::quote_kicad_string(c.sheetfile) << ")\n";
        for (std::size_t pi = 0; pi < c.pins.size(); ++pi) {
            const auto& p = c.pins[pi];
            const double px = static_cast<double>(pi) * 2.0 - 1.0;
            o << "\t\t(pad " << kr::quote_kicad_string(p.number)
              << " smd rect (at " << px << " 0) (size 1.0 1.2) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\")";
            if (!p.net_name.empty()) {
                if (named_nets) {
                    o << " (net " << kr::quote_kicad_string(p.net_name) << ")";
                } else {
                    o << " (net " << net_ids[p.net_name] << " " << kr::quote_kicad_string(p.net_name) << ")";
                }
            }
            o << " (uuid "
              << kr::quote_kicad_string(kr::deterministic_schematic_uuid("test_pcb_pad", c.reference + "." + p.number))
              << "))\n";
        }
        o << "\t)\n";
        x += 10.0;
    }

    // Add a routed track and via on /FILTER_OUT to verify net rename updates copper in place.
    if (named_nets) {
        o << "\t(segment (start 15 12) (end 25 12) (width 0.25) (layer \"F.Cu\") (net \"/FILTER_OUT\") "
             "(uuid \"20000000-0000-4000-8000-000000000001\"))\n";
        o << "\t(via (at 25 12) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"/FILTER_OUT\") "
             "(uuid \"20000000-0000-4000-8000-000000000002\"))\n";
    } else if (net_ids.count("/FILTER_OUT")) {
        const int nid = net_ids["/FILTER_OUT"];
        o << "\t(segment (start 15 12) (end 25 12) (width 0.25) (layer \"F.Cu\") (net " << nid
          << ") (uuid \"20000000-0000-4000-8000-000000000001\"))\n";
        o << "\t(via (at 25 12) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net " << nid
          << ") (uuid \"20000000-0000-4000-8000-000000000002\"))\n";
    }
    o << "\t(embedded_fonts no)\n";
    o << ")\n";
    return o.str();
}

}  // namespace

TEST_CASE("Item 400: deterministic two-sheet schematic generation and built-in symbols",
          "[schematic_writer][item400]") {
    REQUIRE(kr::builtin_schematic_lib_symbol("Device:R").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("Device:C").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("Device:L").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("Device:D").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("Connector_Generic:Conn_01x02").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("Connector_Generic:Conn_01x04").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("power:GND").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("power:+3V3").has_value());
    REQUIRE(kr::builtin_schematic_lib_symbol("power:PWR_FLAG").has_value());
    REQUIRE_FALSE(kr::builtin_schematic_lib_symbol("Unknown:Nope").has_value());

    const auto spec = kr::parse_schematic_spec_json(two_sheet_spec_json());
    const auto files1 = kr::generate_schematic_project(spec);
    const auto files2 = kr::generate_schematic_project(spec);

    REQUIRE(files1.size() == 2);
    REQUIRE(files2.size() == 2);
    for (std::size_t i = 0; i < files1.size(); ++i) {
        CHECK(files1[i].relative_path == files2[i].relative_path);
        CHECK(files1[i].sha256 == files2[i].sha256);
        CHECK(files1[i].content == files2[i].content);
    }

    CHECK(files1[0].content.find("(version 20260306)") != std::string::npos);
    CHECK(files1[0].content.find("(bus\n") != std::string::npos);
    CHECK(files1[0].content.find("(bus_entry\n") != std::string::npos);
    CHECK(files1[0].content.find("(junction\n") != std::string::npos);
    CHECK(files1[0].content.find("(no_connect\n") != std::string::npos);
    CHECK(files1[0].content.find("(global_label \"GLB_SYNC\"") != std::string::npos);
    CHECK(files1[0].content.find("(sheet\n") != std::string::npos);
    CHECK(files1[1].content.find("(hierarchical_label \"IN\"") != std::string::npos);
    CHECK(files1[1].content.find("(hierarchical_label \"OUT\"") != std::string::npos);

    const std::string report = kr::schematic_create_report_json(spec.project_name, files1);
    CHECK(report.find("\"schema_version\": 1") != std::string::npos);
    CHECK(report.find("filter_demo.kicad_sch") != std::string::npos);
    CHECK(report.find("filter.kicad_sch") != std::string::npos);

    // Netlist extraction across root and child sheet.
    std::map<std::string, std::string> mem;
    for (const auto& f : files1) mem[f.relative_path] = f.content;
    const auto nl = kr::extract_schematic_netlist_memory("filter_demo.kicad_sch", mem);
    CHECK(nl.loaded_sheets.size() == 2);
    CHECK(nl.components.size() == 5);  // C1, D1, J1, L1, R1

    auto find_pin_net = [&](const std::string& ref, const std::string& pin) -> std::string {
        for (const auto& c : nl.components) {
            if (c.reference != ref) continue;
            for (const auto& p : c.pins) {
                if (p.number == pin) return p.net_name;
            }
        }
        return "<missing>";
    };

    CHECK(find_pin_net("J1", "1") == "+3V3");
    CHECK(find_pin_net("J1", "2") == "/BUS0");
    CHECK(find_pin_net("J1", "3") == "/BUS1");
    CHECK(find_pin_net("J1", "4") == "GND");
    CHECK(find_pin_net("R1", "1") == "/BUS0");
    CHECK(find_pin_net("R1", "2") == "/FILTER_OUT");
    CHECK(find_pin_net("C1", "1") == "/FILTER_OUT");
    CHECK(find_pin_net("C1", "2") == "GND");
    CHECK(find_pin_net("L1", "1") == "GLB_SYNC");
    CHECK(find_pin_net("L1", "2") == find_pin_net("D1", "2"));  // unlabeled Net-(D1-A) / Net-(L1-Pad2)
    CHECK(find_pin_net("D1", "1").empty());                     // single-pin no-connect
}

TEST_CASE("Item 400: lossless repeatable schematic edits preserve untouched UUIDs and formatting",
          "[schematic_writer][item400]") {
    const auto spec = kr::parse_schematic_spec_json(two_sheet_spec_json());
    const auto files = kr::generate_schematic_project(spec);
    const std::string& root_sch = files[0].content;
    const std::string& child_sch = files[1].content;

    // Empty edit is byte-identical.
    kr::SchematicEditSpec empty_edit;
    const auto noop = kr::apply_schematic_edits(root_sch, empty_edit);
    CHECK_FALSE(noop.modified);
    CHECK(noop.updated_text == root_sch);
    CHECK(noop.input_sha256 == noop.output_sha256);

    // Record untouched UUID of C1 in child sheet before editing.
    const auto child_root = kr::parse_kicad_sexpr(child_sch);
    std::string c1_uuid;
    std::string r1_uuid;
    for (const auto* s : child_root.find_all("symbol")) {
        std::string ref;
        for (const auto* p : s->find_all("property")) {
            if (p->size() >= 3 && p->items[1].atom == "Reference") ref = p->items[2].atom;
        }
        if (ref == "C1") c1_uuid = s->find("uuid")->items[1].atom;
        if (ref == "R1") r1_uuid = s->find("uuid")->items[1].atom;
    }
    REQUIRE_FALSE(c1_uuid.empty());
    REQUIRE_FALSE(r1_uuid.empty());

    // Apply JSON edit batch: add resistor R2, update R1 value/properties, rename FILTER_OUT -> SIG_OUT,
    // add/remove wire, junction, label, bus, bus_entry, no_connect, and sheet pin.
    const std::string edit_json = R"({
  "schema_version": 1,
  "sheets": [
    {
      "target_sheet": "filter_demo.kicad_sch",
      "rename_nets": [
        {"old_name": "FILTER_OUT", "new_name": "SIG_OUT"}
      ],
      "add_wires": [
        {"x1_mm": 132.08, "y1_mm": 48.26, "x2_mm": 142.24, "y2_mm": 48.26}
      ],
      "add_junctions": [
        {"x_mm": 132.08, "y_mm": 48.26}
      ],
      "add_buses": [
        {"x1_mm": 20.32, "y1_mm": 20.32, "x2_mm": 30.48, "y2_mm": 20.32}
      ],
      "add_bus_entries": [
        {"x_mm": 20.32, "y_mm": 20.32, "size_x_mm": 2.54, "size_y_mm": 2.54}
      ],
      "add_no_connects": [
        {"x_mm": 142.24, "y_mm": 48.26}
      ],
      "add_labels": [
        {"text": "EXTRA_LBL", "x_mm": 142.24, "y_mm": 48.26}
      ],
      "add_global_labels": [
        {"text": "GLB_NEW", "shape": "output", "x_mm": 20.32, "y_mm": 30.48}
      ],
      "update_sheets": [
        {
          "target_sheetname": "filter",
          "add_pins": [
            {"name": "AUX", "shape": "passive", "x_mm": 119.38, "y_mm": 55.88, "angle_deg": 0}
          ]
        }
      ]
    },
    {
      "target_sheet": "filter.kicad_sch",
      "add_symbols": [
        {
          "lib_id": "Device:R",
          "reference": "R2",
          "value": "4.7k",
          "footprint": "Resistor_SMD:R_0805_2012Metric",
          "x_mm": 104.14,
          "y_mm": 60.96
        }
      ],
      "add_wires": [
        {"x1_mm": 104.14, "y1_mm": 50.8, "x2_mm": 104.14, "y2_mm": 57.15},
        {"x1_mm": 104.14, "y1_mm": 64.77, "x2_mm": 104.14, "y2_mm": 71.12},
        {"x1_mm": 91.44, "y1_mm": 71.12, "x2_mm": 104.14, "y2_mm": 71.12}
      ],
      "add_hierarchical_labels": [
        {"text": "AUX", "shape": "passive", "x_mm": 114.3, "y_mm": 55.88}
      ],
      "update_symbols": [
        {
          "target_reference": "R1",
          "value": "4.99k",
          "dnp": false,
          "set_properties": {"Tolerance": "1%"}
        }
      ]
    }
  ]
})";

    ScopedTempDir tmp("edits");
    kr::write_schematic_project_files(tmp.dir.string(), files);
    const auto batch = kr::parse_schematic_edit_json(edit_json);
    const auto out_dir = tmp.dir / "edited";
    const auto res1 = kr::apply_schematic_project_edits(
        (tmp.dir / "filter_demo.kicad_sch").string(), batch, out_dir.string());
    const auto out_dir2 = tmp.dir / "edited2";
    const auto res2 = kr::apply_schematic_project_edits(
        (tmp.dir / "filter_demo.kicad_sch").string(), batch, out_dir2.string());

    REQUIRE(res1.size() == 2);
    REQUIRE(res2.size() == 2);
    CHECK(res1[0].output_sha256 == res2[0].output_sha256);
    CHECK(res1[1].output_sha256 == res2[1].output_sha256);

    const std::string edited_root = read_all_text(out_dir / "filter_demo.kicad_sch");
    const std::string edited_child = read_all_text(out_dir / "filter.kicad_sch");

    // Untouched C1 UUID and R1 UUID stay identical!
    CHECK(edited_child.find(c1_uuid) != std::string::npos);
    CHECK(edited_child.find(r1_uuid) != std::string::npos);
    CHECK(edited_child.find("\"4.99k\"") != std::string::npos);
    CHECK(edited_child.find("\"Tolerance\" \"1%\"") != std::string::npos);
    CHECK(edited_child.find("\"R2\"") != std::string::npos);
    CHECK(edited_root.find("\"SIG_OUT\"") != std::string::npos);
    CHECK(edited_root.find("\"FILTER_OUT\"") == std::string::npos);

    // Verify edit JSON report formatting.
    const std::string erep = kr::schematic_edit_report_json(res1);
    CHECK(erep.find("\"schema_version\": 1") != std::string::npos);
    CHECK(erep.find("renamed label FILTER_OUT -> SIG_OUT") != std::string::npos);

    // Now test update_labels, update_sheets rename/remove pin, and remove_* operations.
    const std::string cleanup_json = R"({
  "schema_version": 1,
  "update_labels": [
    {"kind": "label", "target_text": "EXTRA_LBL", "text": "EXTRA_RENAMED", "x_mm": 144.78, "y_mm": 48.26}
  ],
  "update_sheets": [
    {
      "target_sheetname": "filter",
      "sheetname": "filter_stage",
      "rename_pins": [{"old_name": "AUX", "new_name": "AUX2"}],
      "remove_pins": ["AUX2"]
    }
  ],
  "remove_wires": [{"x_mm": 132.08, "y_mm": 48.26, "x2_mm": 142.24, "y2_mm": 48.26}],
  "remove_junctions": [{"x_mm": 132.08, "y_mm": 48.26}],
  "remove_buses": [{"x_mm": 20.32, "y_mm": 20.32, "x2_mm": 30.48, "y2_mm": 20.32}],
  "remove_bus_entries": [{"x_mm": 20.32, "y_mm": 20.32}],
  "remove_no_connects": [{"x_mm": 142.24, "y_mm": 48.26}],
  "remove_labels": ["GLB_NEW"]
})";
    const auto batch_clean = kr::parse_schematic_edit_json(cleanup_json);
    const auto clean_res = kr::apply_schematic_edits(edited_root, batch_clean.sheet_edits.front());
    CHECK(clean_res.modified);
    CHECK(clean_res.updated_text.find("EXTRA_RENAMED") != std::string::npos);
    CHECK(clean_res.updated_text.find("filter_stage") != std::string::npos);
    CHECK(clean_res.updated_text.find("GLB_NEW") == std::string::npos);

    // Also test remove_symbol and remove_sheet.
    kr::SchematicEditSpec rm_spec;
    kr::SchematicRemoveTarget rm_sym;
    rm_sym.reference = "D1";
    rm_spec.remove_symbols.push_back(rm_sym);
    kr::SchematicRemoveTarget rm_sh;
    rm_sh.text = "filter_stage";
    rm_spec.remove_sheets.push_back(rm_sh);
    const auto rm_res = kr::apply_schematic_edits(clean_res.updated_text, rm_spec);
    CHECK(rm_res.removed_count == 2);
    CHECK(rm_res.updated_text.find("\"D1\"") == std::string::npos);
    CHECK(rm_res.updated_text.find("filter_stage") == std::string::npos);
}

TEST_CASE("Item 400: forward and backward PCB sync preserves placement and copper coordinates",
          "[schematic_writer][item400]") {
    const auto spec = kr::parse_schematic_spec_json(two_sheet_spec_json());
    const auto files = kr::generate_schematic_project(spec);

    ScopedTempDir tmp("sync");
    kr::write_schematic_project_files(tmp.dir.string(), files);
    const std::string root_sch = (tmp.dir / "filter_demo.kicad_sch").string();
    const auto nl0 = kr::extract_schematic_netlist_file(root_sch);

    for (bool named_nets : {true, false}) {
        const std::string pcb_text = make_kicad10_board_for_netlist(nl0, named_nets);
        const kr::KiCadPcb pcb0 = kr::read_kicad_pcb(pcb_text);

        // Edit schematic: add R2, rename FILTER_OUT -> SIG_OUT, update R1 value 10k -> 4.7k, remove D1.
        const std::string edit_json = R"({
  "schema_version": 1,
  "sheets": [
    {
      "target_sheet": "filter_demo.kicad_sch",
      "rename_nets": [{"old_name": "FILTER_OUT", "new_name": "SIG_OUT"}],
      "remove_symbols": ["D1"]
    },
    {
      "target_sheet": "filter.kicad_sch",
      "add_symbols": [
        {
          "lib_id": "Device:R",
          "reference": "R2",
          "value": "4.7k",
          "footprint": "Resistor_SMD:R_0805_2012Metric",
          "x_mm": 104.14,
          "y_mm": 60.96
        }
      ],
      "add_wires": [
        {"x1_mm": 104.14, "y1_mm": 50.8, "x2_mm": 104.14, "y2_mm": 57.15},
        {"x1_mm": 104.14, "y1_mm": 64.77, "x2_mm": 104.14, "y2_mm": 71.12},
        {"x1_mm": 91.44, "y1_mm": 71.12, "x2_mm": 104.14, "y2_mm": 71.12}
      ],
      "update_symbols": [
        {"target_reference": "R1", "value": "4.7k"}
      ]
    }
  ]
})";
        const auto edited_dir = tmp.dir / (named_nets ? "ed_named" : "ed_num");
        const auto batch = kr::parse_schematic_edit_json(edit_json);
        kr::apply_schematic_project_edits(root_sch, batch, edited_dir.string());
        const auto nl1 = kr::extract_schematic_netlist_file((edited_dir / "filter_demo.kicad_sch").string());

        const auto sync1 = kr::sync_schematic_to_pcb(nl1, pcb0);
        const auto sync2 = kr::sync_schematic_to_pcb(nl1, pcb0);
        CHECK(sync1.output_pcb_sha256 == sync2.output_pcb_sha256);
        CHECK(sync1.updated_pcb_text == sync2.updated_pcb_text);

        REQUIRE(sync1.added_footprints.size() == 1);
        CHECK(sync1.added_footprints[0].reference == "R2");
        REQUIRE(sync1.removed_footprints.size() == 1);
        CHECK(sync1.removed_footprints[0].reference == "D1");
        REQUIRE(sync1.renamed_nets.size() == 1);
        CHECK(sync1.renamed_nets[0].old_name == "/FILTER_OUT");
        CHECK(sync1.renamed_nets[0].new_name == "/SIG_OUT");
        CHECK(sync1.copper_nets_updated == 2);  // 1 segment + 1 via
        CHECK(sync1.preserved_footprints == 4);
        CHECK(sync1.preserved_copper_items == 2);

        const kr::KiCadPcb pcb1 = kr::read_kicad_pcb(sync1.updated_pcb_text);
        REQUIRE(pcb1.find_footprint("R2") != nullptr);
        CHECK(pcb1.find_footprint("D1") == nullptr);
        CHECK(pcb1.find_footprint("R1")->value == "4.7k");

        // Verify untouched footprints kept exact placement coordinates.
        for (const char* ref : {"C1", "J1", "L1", "R1"}) {
            const auto* before_fp = pcb0.find_footprint(ref);
            const auto* after_fp = pcb1.find_footprint(ref);
            REQUIRE(before_fp != nullptr);
            REQUIRE(after_fp != nullptr);
            CHECK(before_fp->position_um.x == after_fp->position_um.x);
            CHECK(before_fp->position_um.y == after_fp->position_um.y);
            CHECK(before_fp->rotation_deg == after_fp->rotation_deg);
        }
        // Verify routed segment and via kept exact coordinates and moved to /SIG_OUT.
        REQUIRE(pcb1.segments.size() == 1);
        CHECK(pcb1.segments[0].start_um.x == pcb0.segments[0].start_um.x);
        CHECK(pcb1.segments[0].end_um.x == pcb0.segments[0].end_um.x);
        CHECK(pcb1.segments[0].net_name == "/SIG_OUT");
        REQUIRE(pcb1.vias.size() == 1);
        CHECK(pcb1.vias[0].position_um.x == pcb0.vias[0].position_um.x);
        CHECK(pcb1.vias[0].net_name == "/SIG_OUT");

        const std::string sjson = kr::board_sync_report_json(sync1);
        CHECK(sjson.find("\"direction\": \"forward\"") != std::string::npos);
        CHECK(sjson.find("\"/SIG_OUT\"") != std::string::npos);

        // Test backward sync: modify R1 value & reference and rename /SIG_OUT -> /FINAL_OUT on PCB.
        if (named_nets) {
            std::string back_pcb_text = sync1.updated_pcb_text;
            const auto replace_all = [](std::string& s, const std::string& from, const std::string& to) {
                std::size_t pos = 0;
                while ((pos = s.find(from, pos)) != std::string::npos) {
                    s.replace(pos, from.size(), to);
                    pos += to.size();
                }
            };
            replace_all(back_pcb_text, "(property \"Value\" \"4.7k\"", "(property \"Value\" \"22k\"");
            replace_all(back_pcb_text, "\"/SIG_OUT\"", "\"/FINAL_OUT\"");
            const kr::KiCadPcb back_pcb = kr::read_kicad_pcb(back_pcb_text);
            const auto back_dir = tmp.dir / "back_sch";
            const auto brep = kr::sync_pcb_to_schematic(
                back_pcb, (edited_dir / "filter_demo.kicad_sch").string(), back_dir.string());
            CHECK(brep.direction == "backward");
            CHECK(brep.renamed_nets.size() == 1);
            CHECK(brep.renamed_nets[0].new_name == "/FINAL_OUT");
            const std::string back_root = read_all_text(back_dir / "filter_demo.kicad_sch");
            const std::string back_child = read_all_text(back_dir / "filter.kicad_sch");
            CHECK(back_root.find("\"FINAL_OUT\"") != std::string::npos);
            CHECK(back_child.find("\"22k\"") != std::string::npos);
            const std::string bjson = kr::board_sync_report_json(brep);
            CHECK(bjson.find("\"direction\": \"backward\"") != std::string::npos);
        }
    }
}

TEST_CASE("Item 400: CLI create, edit, sync, and error validation", "[schematic_writer][item400]") {
    ScopedTempDir tmp("cli");
    const fs::path spec_file = tmp.dir / "spec.json";
    write_all_text(spec_file, two_sheet_spec_json());

    const fs::path sch_dir = tmp.dir / "sch";
    const fs::path create_rep = tmp.dir / "create.json";
    std::ostringstream out, err;
    int rc = kr::run_cli({"--sch-create", spec_file.string(), "--sch-out", sch_dir.string(),
                          "--report", create_rep.string()},
                         out, err);
    CHECK(rc == 0);
    CHECK(err.str().empty());
    CHECK(fs::is_regular_file(sch_dir / "filter_demo.kicad_sch"));
    CHECK(fs::is_regular_file(sch_dir / "filter.kicad_sch"));
    CHECK(read_all_text(create_rep).find("filter_demo.kicad_sch") != std::string::npos);

    // Create PCB from extracted netlist, edit schematic via CLI, then forward & backward sync via CLI.
    const auto nl0 = kr::extract_schematic_netlist_file((sch_dir / "filter_demo.kicad_sch").string());
    const fs::path pcb_in = tmp.dir / "board.kicad_pcb";
    write_all_text(pcb_in, make_kicad10_board_for_netlist(nl0, true));

    const fs::path edit_file = tmp.dir / "edit.json";
    write_all_text(edit_file, R"({"schema_version":1,"rename_nets":[{"old_name":"FILTER_OUT","new_name":"VOUT"}]})");
    const fs::path edit_rep = tmp.dir / "edit.json.out";
    out.str("");
    err.str("");
    rc = kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                      "--sch-edit", edit_file.string(),
                      "--report", edit_rep.string()},
                     out, err);
    CHECK(rc == 0);
    CHECK(read_all_text(sch_dir / "filter_demo.kicad_sch").find("\"VOUT\"") != std::string::npos);

    const fs::path pcb_out = tmp.dir / "synced.kicad_pcb";
    const fs::path sync_rep = tmp.dir / "sync.json";
    out.str("");
    err.str("");
    rc = kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                      "--pcb-in", pcb_in.string(),
                      "--sch-sync", "forward",
                      "--pcb-out", pcb_out.string(),
                      "--report", sync_rep.string()},
                     out, err);
    CHECK(rc == 0);
    CHECK(read_all_text(pcb_out).find("\"/VOUT\"") != std::string::npos);
    CHECK(read_all_text(sync_rep).find("\"/VOUT\"") != std::string::npos);

    // Backward sync via CLI (both stdout and --report).
    const fs::path back_dir = tmp.dir / "back";
    out.str("");
    err.str("");
    rc = kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                      "--pcb-in", pcb_out.string(),
                      "--sch-sync", "backward",
                      "--sch-out", back_dir.string()},
                     out, err);
    CHECK(rc == 0);
    CHECK(out.str().find("\"direction\": \"backward\"") != std::string::npos);

    const fs::path back_rep = tmp.dir / "back.json";
    out.str("");
    err.str("");
    rc = kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                      "--pcb-in", pcb_out.string(),
                      "--sch-sync", "backward",
                      "--sch-out", back_dir.string(),
                      "--report", back_rep.string()},
                     out, err);
    CHECK(rc == 0);
    CHECK(read_all_text(back_rep).find("\"direction\": \"backward\"") != std::string::npos);

    // Stdout output for --sch-create and --sch-edit.
    const fs::path sch_dir_stdout = tmp.dir / "sch_stdout";
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-create", spec_file.string(), "--sch-out", sch_dir_stdout.string()}, out, err) == 0);
    CHECK(out.str().find("filter_demo.kicad_sch") != std::string::npos);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-in", (sch_dir_stdout / "filter_demo.kicad_sch").string(),
                       "--sch-edit", edit_file.string()},
                      out, err) == 0);
    CHECK(out.str().find("renamed label") != std::string::npos);

    // Error paths: missing values, invalid flags, missing required options, bad files, malformed JSON.
    for (const char* flag : {"--sch-create", "--sch-edit", "--sch-in", "--sch-out", "--sch-sync"}) {
        out.str("");
        err.str("");
        CHECK(kr::run_cli({flag}, out, err) == 64);
    }
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-sync", "sideways"}, out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-create", spec_file.string()}, out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-edit", edit_file.string()}, out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-create", spec_file.string(), "--sch-edit", edit_file.string()}, out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string()}, out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                       "--pcb-in", pcb_in.string(), "--sch-sync", "forward"},
                      out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-sync", "forward"}, out, err) == 64);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-create", (tmp.dir / "missing.json").string(), "--sch-out", sch_dir.string()},
                      out, err) == 1);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                       "--sch-edit", (tmp.dir / "missing_edit.json").string()},
                      out, err) == 1);
    const fs::path bad_json = tmp.dir / "bad.json";
    write_all_text(bad_json, "{not json}");
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-create", bad_json.string(), "--sch-out", sch_dir.string()}, out, err) == 1);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-in", (sch_dir / "filter_demo.kicad_sch").string(),
                       "--sch-edit", bad_json.string()},
                      out, err) == 1);
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--sch-in", (tmp.dir / "missing.kicad_sch").string(),
                       "--pcb-in", pcb_in.string(), "--sch-sync", "forward",
                       "--pcb-out", pcb_out.string()},
                      out, err) == 1);

    CHECK_THROWS(kr::parse_schematic_spec_json(R"({"schema_version":2,"root_sheet":{}})"));
    CHECK_THROWS(kr::parse_schematic_spec_json(R"({"schema_version":1,"unknown":1,"root_sheet":{}})"));
    CHECK_THROWS(kr::parse_schematic_spec_json(
        R"({"schema_version":1,"root_sheet":{"file_name":"../escape.kicad_sch"}})"));
    CHECK_THROWS(kr::parse_schematic_edit_json(R"({"schema_version":99})"));
    CHECK_THROWS(kr::apply_schematic_edits("(kicad_pcb (version 20260206))",
                                           kr::parse_schematic_edit_json(
                                               R"({"schema_version":1,"remove_symbols":["R99"]})")
                                               .sheet_edits.front()));
}

TEST_CASE("Validate a complete QFN pin table before emitting a library", "[item602]") {
    const std::string header = "pin,signal,type,pad\n";
    std::string csv = header + "1,VDD,power_in,2\n2,GND,power_in,1\n";
    std::string footprint = "(footprint QFN (pad \"\" np_thru_hole circle)";
    for (int i = 1; i <= 64; ++i) {
        const auto number = std::to_string(i);
        footprint += "(pad " + number + " smd rect)";
        if (i > 2) csv += number + ",\"Data," + number + "\",bidirectional," + number + "\n";
    }
    footprint += ")";
    const auto data = kr::import_pin_table("IC", csv, footprint, 64);
    CHECK(data == kr::import_pin_table("IC", csv, footprint, 64));
    const auto library = kr::parse_kicad_sexpr(data);
    REQUIRE(library.head() == "kicad_symbol_lib");
    const auto* symbol = library.find("symbol");
    REQUIRE(symbol);
    const auto units = symbol->find_all("symbol");
    REQUIRE(units.size() == 2);
    const auto pins = units.back()->find_all("pin");
    REQUIRE(pins.size() == 64);
    CHECK(pins.front()->find("number")->atom_at(1) == "2");
    CHECK(pins.back()->find("name")->atom_at(1) == "Data,64");
    CHECK(data.find("\"HR.Pin.1\" \"2\"") != std::string::npos);
    CHECK_THROWS_AS(kr::import_pin_table("IC", csv.substr(0, csv.find("64,\"Data")), footprint, 64),
                    std::invalid_argument);
    csv.replace(csv.find("64,\"Data"), 2, "63");
    CHECK_THROWS_AS(kr::import_pin_table("IC", csv, footprint, 64), std::invalid_argument);
}

TEST_CASE("Refuse missing types, malformed rows and incomplete pad maps", "[item602]") {
    const std::string header = "pin,signal,type,pad\n";
    const std::string package = "(footprint Pair (pad 1 smd rect) (pad 2 smd rect))";
    const auto check = [&](const std::string& row) {
        return kr::import_pin_table("IC", header + "1,A,input,1\n" + row, package, 2);
    };
    CHECK_FALSE(check("A1,IO,passive,2").empty());
    for (const auto* row : {"3,IO,input,2", "2,VDD_2,passive,2", "2,GND,,2", "2,gnd,passive,2", "2,VCC,input,2", "2,A,made_up,2",
                            "2,A,input", "2,A,input,3", "2,A,input,1", " 2,A,input,2",
                            "2,\"A\nB\",input,2", "2,\"A,input,2"}) {
        CHECK_THROWS_AS(check(row), std::invalid_argument);
    }
    const auto single = header + "1,A,input,1";
    CHECK_THROWS_AS(kr::import_pin_table("IC", single, package, 1), std::invalid_argument);
    CHECK_THROWS_AS(kr::import_pin_table("IC", header, package, 0), std::invalid_argument);
    CHECK_THROWS_AS(kr::import_pin_table("IC", "bad", package, 1), std::invalid_argument);
    CHECK_THROWS_AS(kr::import_pin_table("bad:id", single, package, 1), std::invalid_argument);
}

TEST_CASE("Each editor symbol matches the standalone KiCad library", "[schematic_writer][item1044]") {
    const auto& bytes = kr::companion_symbol_library();
    CHECK(bytes.find('\r') == std::string::npos);
    const auto library = kr::parse_kicad_sexpr(bytes);
    REQUIRE(library.head() == "kicad_symbol_lib");
    REQUIRE(library.find_all("symbol").size() == 30);
    std::map<std::string, std::string> definitions;
    for (const auto* node : library.find_all("symbol")) {
        auto part = kr::read_schematic_library_symbol(*node, bytes);
        REQUIRE_FALSE(part.pins.empty());
        REQUIRE(part.lib_id.find(':') == std::string::npos);
        auto text = part.source_symbol;
        text.insert(text.find('"') + 1, "HyperRoute:");
        REQUIRE(definitions.emplace("HyperRoute:" + part.lib_id, text).second);
    }
    kr::SchematicProjectSpec spec;
    spec.register_symbol_library = true;
    for (const auto& [id, part] : kr::builtin_schematic_symbols()) {
        auto& symbol = spec.root_sheet.symbols.emplace_back();
        symbol.lib_id = id;
        symbol.reference = part.ref_prefix + std::to_string(spec.root_sheet.symbols.size());
    }
    const auto sheet = kr::generate_schematic_project(spec).front().content;
    CHECK(sheet == kr::generate_schematic_project(spec).front().content);
    CHECK(sheet == kr::use_companion_symbols(sheet));
    CHECK(sheet.find('\r') == std::string::npos);
    const auto root = kr::parse_kicad_sexpr(sheet);
    const auto* libs = root.find("lib_symbols");
    REQUIRE(libs);
    REQUIRE(libs->find_all("symbol").size() == definitions.size());
    for (const auto* node : libs->find_all("symbol")) {
        const auto& expected = definitions.at(node->atom_at(1));
        CHECK(sheet.substr(node->byte_start, node->byte_end - node->byte_start) == expected);
    }
    for (const auto* node : root.find_all("symbol")) {
        REQUIRE(node->find("lib_id"));
        CHECK(definitions.erase(node->find("lib_id")->atom_at(1)) == 1);
    }
    CHECK(definitions.empty());
}

TEST_CASE("Register the library once and preserve project data", "[schematic_writer][item1044]") {
    ScopedTempDir tmp("register");
    const auto table = tmp.dir / "sym-lib-table";
    const auto library = tmp.dir / "HyperRoute.kicad_sym";
    const auto settings = tmp.dir / "filter_demo.kicad_pro";
    const auto spec = tmp.dir / "create.json";
    const auto sheet = tmp.dir / "filter_demo.kicad_sch";
    auto json = two_sheet_spec_json();
    json.insert(1, R"("register_symbol_library":true,)");
    const std::string start = R"("symbols": [)";
    json.insert(json.find(start) + start.size(),
                R"({"lib_id":"Custom:TestBuf","reference":"U42","x_mm":10,"y_mm":10},)");
    write_all_text(spec, json);
    const std::string user = R"((sym_lib_table (version 7)
  # Keep this entry.
  (lib (name "My Parts") (type "KiCad") (uri "${KIPRJMOD}/own.kicad_sym") (options "") (descr "a ) b"))
)";
    write_all_text(table, user + ")\n");
    write_all_text(settings, R"({"board":{}})");
    std::ostringstream out, err;
    const auto create = [&](const fs::path& report) {
        return kr::run_cli({"--sch-create", spec.string(), "--sch-out", tmp.dir.string(),
                            "--report", report.string()}, out, err);
    };
    REQUIRE(create(table) != 0);
    CHECK(read_all_text(table) == user + ")\n");
    REQUIRE(create(tmp.dir / "first.json") == 0);
    const auto saved = read_all_text(table);
    CHECK(saved.starts_with(user));
    CHECK(saved.find('\r') == std::string::npos);
    CHECK(saved.find("${KIPRJMOD}/HyperRoute.kicad_sym") != std::string::npos);
    CHECK(kr::parse_kicad_sexpr(saved).find_all("lib").size() == 2);
    CHECK(read_all_text(library) == kr::companion_symbol_library());
    CHECK(read_all_text(sheet).find("Custom:TestBuf") != std::string::npos);
    REQUIRE(create(tmp.dir / "second.json") == 0);
    CHECK(read_all_text(table) == saved);
    CHECK(read_all_text(settings) == R"({"board":{}})");
    CHECK(read_all_text(tmp.dir / "first.json") == read_all_text(tmp.dir / "second.json"));
}

TEST_CASE("A library conflict leaves the project intact", "[schematic_writer][item1044]") {
    ScopedTempDir tmp("conflict");
    const auto table = tmp.dir / "sym-lib-table";
    const auto library = tmp.dir / "HyperRoute.kicad_sym";
    const auto sheet = tmp.dir / "test.kicad_sch";
    write_all_text(sheet, "original");
    const auto save = [&] {
        kr::write_schematic_project_files(tmp.dir.string(), {{"test.kicad_sch", "replacement", {}}}, true);
    };
    for (const auto* invalid : {"(sym_lib_table", "(fp_lib_table)", "(sym_lib_table (lib))",
             R"((sym_lib_table (lib (name "HyperRoute") (type "KiCad") (uri "user.kicad_sym"))))",
             R"((sym_lib_table (lib (name "HyperRoute") (type "KiCad") (uri "${KIPRJMOD}/HyperRoute.kicad_sym") (disabled))))"}) {
        write_all_text(table, invalid);
        CHECK_THROWS(save());
        CHECK(read_all_text(table) == invalid);
        CHECK_FALSE(fs::exists(library));
        CHECK_FALSE(fs::exists(tmp.dir / "test.kicad_pro"));
    }
    const std::string entry = R"((lib (name "HyperRoute") (type "KiCad") (uri "${KIPRJMOD}/HyperRoute.kicad_sym")))";
    const auto duplicate = "(sym_lib_table " + entry + entry + ")";
    write_all_text(table, duplicate);
    CHECK_THROWS(save());
    CHECK(read_all_text(table) == duplicate);
    CHECK_FALSE(fs::exists(library));
    write_all_text(table, "(sym_lib_table)");
    write_all_text(library, "user file");
    CHECK_THROWS(save());
    CHECK(read_all_text(library) == "user file");
    CHECK(read_all_text(table) == "(sym_lib_table)");
    CHECK(read_all_text(sheet) == "original");
    CHECK_THROWS(kr::write_schematic_project_files(tmp.dir.string(), {{"sym-lib-table", {}, {}}}, true));
}

TEST_CASE("Only exact built-in definitions change on opt-in edits", "[schematic_writer][item1044]") {
    const std::string custom = R"((kicad_sch (lib_symbols (symbol "Device:R" (property "Value" "Mine")))
        (symbol (lib_id "Device:R"))))";
    CHECK(kr::use_companion_symbols(custom) == custom);
    CHECK(kr::use_companion_symbols("(kicad_sch)") == "(kicad_sch)");
    CHECK_THROWS(kr::use_companion_symbols(R"((kicad_sch (lib_symbols (symbol "HyperRoute:R"))))"));
    CHECK_THROWS(kr::use_companion_symbols(R"((kicad_sch (lib_symbols (symbol "A") (symbol "A"))))"));
    ScopedTempDir tmp("edit");
    const auto input = tmp.dir / "plain.kicad_sch";
    const auto output = tmp.dir / "copy.kicad_sch";
    const auto edit = tmp.dir / "edit.json";
    const auto report = tmp.dir / "report.json";
    kr::SchematicProjectSpec spec;
    auto& symbol = spec.root_sheet.symbols.emplace_back();
    symbol.lib_id = "Device:R";
    symbol.reference = "R1";
    symbol.value = "Device:R";
    const auto text = kr::generate_schematic_project(spec).front().content;
    write_all_text(input, text);
    write_all_text(edit, R"({"schema_version":1,"register_symbol_library":true})");
    std::ostringstream out, err;
    const auto run = [&](const fs::path& target) {
        return kr::run_cli({"--sch-edit", edit.string(), "--sch-in", input.string(), "--sch-out",
                            output.string(), "--report", target.string()}, out, err);
    };
    REQUIRE(run(tmp.dir / "HyperRoute.kicad_sym") != 0);
    REQUIRE(run(report) == 0);
    const auto converted = read_all_text(output);
    CHECK(converted.find(R"((lib_id "HyperRoute:R"))") != std::string::npos);
    CHECK(converted.find(R"((property "Value" "Device:R")") != std::string::npos);
    CHECK(read_all_text(report).find(kr::input_sha256(converted)) != std::string::npos);
    CHECK(read_all_text(input) == text);
    CHECK(read_all_text(tmp.dir / "copy.kicad_pro") == "{}\n");
    const auto batch = kr::parse_schematic_edit_json(R"({"schema_version":1,"register_symbol_library":true,"sheets":[{}]})");
    const auto results = kr::apply_schematic_project_edits(output.string(), batch);
    REQUIRE(results.size() == 1);
    CHECK_FALSE(results.front().modified);
    CHECK(read_all_text(output) == converted);
}
