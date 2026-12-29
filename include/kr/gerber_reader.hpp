// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room Gerber RS-274X (with X2/X3 attributes), .gbrjob / versioned manifest,
// and XNC / Excellon drill reader (plan item 167).
// All coordinates are in micrometres with Y up.

#include <map>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_input.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/input_facts.hpp"

namespace kr {

namespace detail {

// Static bounding-box tree. Queries return source indices in file order so
// polarity, equal-distance witnesses and connectivity unions keep their order.
class GerberBoxIndex {
public:
    template<class GetBox>
    GerberBoxIndex(std::size_t count, GetBox get_box) {
        entries_.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto box = get_box(i);
            if (!box.empty()) entries_.push_back({box, i});
        }
        if (!entries_.empty()) build(0, entries_.size());
    }

    std::vector<std::size_t> query(const Box& box, double margin, std::size_t first = 0,
                                   std::size_t* tested = nullptr) const;

private:
    struct Entry {
        Box box;
        std::size_t id;
    };
    struct Node {
        Box box;
        std::size_t begin, end, right;
    };
    std::vector<Entry> entries_;
    std::vector<Node> nodes_;
    void build(std::size_t begin, std::size_t end);
};

}  // namespace detail

enum class GerberFileRole {
    Copper,
    Profile,
    Drill,
    SolderMask,
    Silkscreen,
    Paste,
    Other,
};

enum class GerberPolarity {
    Dark,
    Clear,
};

enum class GerberDrillPlating {
    Unknown,
    Plated,
    NonPlated,
};

enum class GerberDrillCutKind {
    StraightG85,
    StraightRouted,
    Compound,
};

struct GerberManifestFile {
    std::string path;
    GerberFileRole role = GerberFileRole::Other;
    std::string name;
    int copper_index = -1;  // 0 = top copper, N-1 = bottom copper; -1 if non-copper
    GerberDrillPlating plating = GerberDrillPlating::Unknown;
    int span_from = -1;  // inclusive 0-based top copper index; -1 if unspecified
    int span_to = -1;    // inclusive 0-based bottom copper index; -1 if unspecified
    bool required = true;
    bool has_declared_origin = false;
    Vec2 declared_origin_um{};
    std::string drill_function;  // Preserve mixed plating and span qualifiers from the job.
};

struct GerberStackPly {
    std::string type;
    std::string name;
    double thickness_um = 0.0;
    std::string material;
    double epsilon_r = 0.0;
};

struct GerberJobSpec {
    unsigned manifest_version = 1;
    std::string source_name;
    std::string source_sha256;
    bool has_size = false;
    double size_x_um = 0.0;
    double size_y_um = 0.0;
    int copper_layer_count = 0;
    bool drills_not_required = false;
    double registration_tolerance_um = 25.0;
    std::vector<std::string> copper_layer_names;
    std::vector<GerberManifestFile> files;
    std::vector<GerberStackPly> stackup;
    std::vector<std::string> warnings;
};

struct GerberShapeOp {
    GerberPolarity polarity = GerberPolarity::Dark;
    Shape shape;
    std::string net_attr;
    std::string component_attr;
    std::string pin_attr;
    std::string aper_function;
    bool is_flash = false;
    bool is_region = false;
    bool is_arc = false;
    Vec2 anchor_um{};
};

struct GerberProfileSegment {
    Vec2 a;
    Vec2 b;
};

// Keep the plot commands for the export check. A chord can hide a gap or a tangent.
struct GerberProfileDraw {
    Vec2 a, b, center;
    int direction = 0;  // 0 line, +1 counterclockwise, -1 clockwise
};

struct GerberLayerData {
    std::string name;
    std::string path;
    std::string sha256;
    GerberFileRole role = GerberFileRole::Other;
    int copper_index = -1;
    std::string unit;  // "mm", "in", or empty if missing
    double precision_um = 0.0;
    bool has_format = false;
    bool file_polarity_negative = false;
    std::map<std::string, std::string> file_attributes;
    std::vector<GerberShapeOp> ops;
    // Centerline segments recorded for Profile layers (straight draws and discretized arcs).
    std::vector<GerberProfileSegment> profile_segments;
    std::vector<GerberProfileDraw> profile_draws;
    // Closed region contours recorded for Profile layers.
    std::vector<std::vector<Vec2>> profile_regions;
    Box bbox_um;
    std::vector<std::string> warnings;
};

struct GerberHole {
    std::string source_file;
    int tool_id = 0;
    Vec2 start_um{};
    Vec2 end_um{};
    double diameter_um = 0.0;
    bool is_slot = false;
    int cut_id = -1;  // 0-based cut index in source_file for routed/G85 cuts; -1 for round drill hits
    GerberDrillPlating plating = GerberDrillPlating::Unknown;
    int span_from = -1;
    int span_to = -1;
    std::string net_attr;
    std::string component_attr;
    std::string pin_attr;

    Shape shape() const;
};

struct GerberDrillCut {
    std::string source_file;
    int cut_index = 0;  // 0-based cut index within source_file
    int tool_id = 0;
    double diameter_um = 0.0;
    GerberDrillCutKind kind = GerberDrillCutKind::StraightG85;
    GerberDrillPlating plating = GerberDrillPlating::Unknown;
    int span_from = -1;
    int span_to = -1;
    Vec2 start_um{};
    Vec2 end_um{};
    int move_count = 0;
    bool has_arc = false;
    std::string net_attr;
    std::string component_attr;
    std::string pin_attr;
};

struct GerberDrillData {
    std::string path;
    std::string sha256;
    std::string unit;  // "mm", "in", or empty if missing
    double precision_um = 0.0;
    GerberDrillPlating plating = GerberDrillPlating::Unknown;
    int span_from = -1;
    int span_to = -1;
    std::map<std::string, std::string> file_attributes;
    std::vector<GerberHole> holes;
    std::vector<GerberDrillCut> cuts;
    Box bbox_um;
    std::vector<std::string> warnings;
};

struct GerberCopperIsland {
    int id = -1;
    int layer_index = -1;
    std::string layer_name;
    std::vector<Vec2> outer_um;
    std::vector<std::vector<Vec2>> holes_um;
    double area_um2 = 0.0;
    Box bbox_um;
    std::vector<std::string> observed_nets;
    std::vector<std::string> observed_components;
    std::vector<std::string> observed_pins;
    bool has_net_conflict = false;
    bool has_component_conflict = false;

    Shape to_shape() const;
};

struct GerberConnectedGroup {
    int id = -1;
    std::vector<int> island_ids;
    std::vector<int> hole_indices;
    std::vector<int> layer_indices;
    double total_area_um2 = 0.0;
    Box bbox_um;
    std::vector<std::string> observed_nets;
    std::vector<std::string> observed_components;
    std::vector<std::string> observed_pins;
    bool has_net_conflict = false;
};

struct GerberAttributeConflict {
    std::string kind;  // "net", "component", or "pin"
    int group_id = -1;
    int island_id = -1;
    int layer_index = -1;
    std::vector<std::string> values;
    std::string message;
};

struct GerberDesignSupplement {
    struct Terminal {
        std::string component;
        std::string pin;
        std::string net;
        std::string source_id;
        Vec2 pos_um{};
        std::vector<std::string> layers;
        std::vector<LayerShape> copper;
        double drill_um = 0.0;
        bool plated = false;
    };
    struct NetRule {
        std::string name;
        std::vector<std::string> terminals;  // "REF-PIN" or source_id
        double width_um = 0.0;
        double clearance_um = 0.0;
        std::string class_name;
        std::string via_name;
    };
    struct ViaSpec {
        std::string name;
        double diameter_um = 0.0;
        double drill_um = 0.0;
        int layer_from = -1;
        int layer_to = -1;
        ViaKind kind = ViaKind::Through;
    };
    struct KeepoutSpec {
        Keepout::Kind kind = Keepout::Kind::All;
        std::string layer;  // empty or "*" = all layers
        Shape shape;
        double clearance_um = -1.0;
        std::string name;
    };
    struct Rules {
        bool supplied = false;
        double default_width_um = 0.0;
        double default_clearance_um = 0.0;
        double edge_clearance_um = 0.0;
        double hole_clearance_um = 0.0;
        std::vector<ViaSpec> vias;
    };

    unsigned version = 1;
    std::string source_name;
    std::string source_sha256;
    std::vector<Terminal> terminals;
    std::vector<NetRule> nets;
    std::vector<KeepoutSpec> keepouts;
    bool keepouts_supplied = false;
    Rules rules;
    bool has_outline_override = false;
    std::vector<std::vector<Vec2>> outline_override_um;
    std::vector<Shape> cutout_override_um;
};

struct GerberPackage {
    std::string job_path;
    std::string job_text;
    std::map<std::string, std::string> files;
    std::optional<GerberDesignSupplement> supplement;
    InputBudget budget{};
    double registration_tolerance_um = 25.0;
};

struct GerberReadResult {
    Board board;
    GerberJobSpec job;
    std::vector<GerberLayerData> layers;
    std::vector<GerberDrillData> drills;
    std::vector<std::vector<Vec2>> profile_outlines_um;
    std::vector<std::vector<Vec2>> profile_cutouts_um;
    std::vector<GerberHole> holes;
    std::vector<GerberDrillCut> drill_cuts;
    std::vector<GerberCopperIsland> islands;
    std::vector<GerberConnectedGroup> groups;
    std::vector<GerberAttributeConflict> attribute_conflicts;

    std::vector<InputPad> reference_pads() const;
    InputEligibility check(InputOperation operation) const;
};

struct GerberPhysicalConnectivity {
    bool file_registration_ok = true;
    bool drill_registration_ok = true;
    std::vector<std::vector<int>> hole_touched_islands;
    std::vector<GerberConnectedGroup> physical_groups;
};

struct GerberView {
    std::string html;
    std::vector<std::filesystem::path> inputs;
    bool partial = false;
};
GerberView inspect_gerber_html(const std::filesystem::path& input, const std::filesystem::path& audit);

GerberJobSpec parse_gerber_job(std::string_view json_text, std::string source_name = "job.gbrjob");
GerberLayerData parse_gerber_layer(std::string_view text, std::string source_name, InputBudget& budget,
                                   bool keep_profile = false, bool inspection = false);
GerberDrillData parse_excellon_drill(std::string_view text, std::string source_name, InputBudget& budget,
                                     int num_copper_layers = 0);
GerberDesignSupplement parse_gerber_supplement(std::string_view json_text,
                                               std::string source_name = "supplement.json");
GerberReadResult read_gerber_package(const GerberPackage& pkg);
GerberReadResult read_gerber_directory(const std::string& dir_path, const std::string& job_filename = "",
                                       const std::string& supplement_filename = "", InputBudget budget = {});

// Reconstruct physical copper-and-plated-drill connected groups solely from
// surviving copper islands and plated drill barrel geometry, without consulting
// any design netlist or X2/X3 net labels to merge islands.
GerberPhysicalConnectivity build_gerber_physical_connectivity(const GerberReadResult& res);

namespace detail {
// Inspection already needs physical connectivity for the group and drill tables.
FabProfileAuditReport audit_gerber_with_connectivity(const GerberReadResult& res,
                                                     const GerberPhysicalConnectivity& phys,
                                                     const FabCapabilityProfile* profile);
}  // namespace detail

// Serialize GerberReadResult, physical islands/groups, and fabrication profile audit
// (width-eroded connectivity, hole-class clearances, copper spacing, surcharges)
// to deterministic schema_version=1 JSON.
std::string gerber_inspect_json(const GerberReadResult& res);
std::string gerber_inspect_json(const GerberReadResult& res, const FabCapabilityProfile& profile);

}  // namespace kr
