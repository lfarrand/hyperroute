// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class GuiCategory {
    QuickStart = 0,
    RoutingSearch = 1,
    DiffPairsLength = 2,
    PowerPlanes = 3,
    PlacementFloorplan = 4,
    AuditsSignoff = 5,
    ThermalDc = 6,
    FabAssembly = 7,
    LiveReports = 8,
    AdvancedPerf = 9,
};

constexpr std::size_t kGuiCategoryCount = 10;

enum class GuiOptionType {
    BoolFlag = 0,
    TriStateFlag = 1,
    EnumChoice = 2,
    Int = 3,
    Double = 4,
    FilePath = 5,
    DirPath = 6,
    String = 7,
    RepeatableList = 8,
};

enum class GuiTriState {
    Auto = 0,
    On = 1,
    Off = 2,
};

enum class GuiShellStyle {
    Posix = 0,
    PowerShell = 1,
    Cmd = 2,
};

enum class GuiIssueSeverity {
    Warning = 0,
    Error = 1,
};

struct GuiOptionSpec {
    std::string id;
    std::string flag;
    std::string alias_flag;
    std::string negate_flag;
    std::string label;
    std::string summary;
    std::string help;
    GuiCategory category = GuiCategory::QuickStart;
    std::string group;
    GuiOptionType type = GuiOptionType::BoolFlag;
    bool advanced = false;
    bool is_output_path = false;
    std::string file_filter;
    std::string unit;
    std::string placeholder;
    bool has_min = false;
    bool has_max = false;
    bool min_exclusive = false;
    double min_val = 0.0;
    double max_val = 0.0;
    std::vector<std::string> choices;
    bool default_bool = false;
    std::int64_t default_int = 0;
    double default_double = 0.0;
    std::string default_string;
};

struct GuiOptionValue {
    bool is_set = false;
    bool bool_val = false;
    GuiTriState tri_val = GuiTriState::Auto;
    std::int64_t int_val = 0;
    double double_val = 0.0;
    std::string str_val;
    std::vector<std::string> list_val;
};

struct GuiPresetSpec {
    std::string id;
    std::string title;
    std::string subtitle;
    GuiCategory landing_category = GuiCategory::QuickStart;
};

struct GuiValidationIssue {
    GuiIssueSeverity severity = GuiIssueSeverity::Error;
    std::string option_id;
    std::string message;
};

struct GuiFilterMatch {
    std::size_t option_index = 0;
    int score = 0;
};

const std::vector<GuiOptionSpec>& gui_option_catalog();
const GuiOptionSpec* gui_find_option(std::string_view id);
const GuiOptionSpec* gui_find_option_by_flag(std::string_view flag);
std::set<std::string> gui_catalog_cli_flags();

const char* gui_category_label(GuiCategory cat);
const char* gui_category_short_label(GuiCategory cat);
const char* gui_category_description(GuiCategory cat);
const char* gui_option_type_label(GuiOptionType type);

const std::vector<GuiPresetSpec>& gui_presets();

class GuiOptionState {
public:
    GuiOptionState();

    void reset_all();
    void reset_option(std::string_view id);

    const GuiOptionValue& value(std::string_view id) const;
    GuiOptionValue& mutable_value(std::string_view id);

    void set_bool(std::string_view id, bool v);
    void set_tri(std::string_view id, GuiTriState v);
    void set_int(std::string_view id, std::int64_t v);
    void set_double(std::string_view id, double v);
    void set_string(std::string_view id, std::string v);
    void set_list(std::string_view id, std::vector<std::string> items);
    void add_list_item(std::string_view id, std::string item);
    void remove_list_item(std::string_view id, std::size_t index);

    bool is_modified(std::string_view id) const;
    std::size_t modified_count() const;
    std::size_t modified_count_in_category(GuiCategory cat) const;

    bool apply_preset(std::string_view preset_id);
    const std::string& active_preset() const { return active_preset_; }

private:
    std::map<std::string, GuiOptionValue, std::less<>> values_;
    std::string active_preset_ = "default_route";
};

// Search and filter options across name, flag, alias, description, group, and category.
// When query is non-empty, searches across all categories and includes advanced options.
std::vector<GuiFilterMatch> gui_filter_options(const GuiOptionState& state,
                                               std::string_view query,
                                               bool filter_by_category,
                                               GuiCategory category,
                                               bool show_advanced,
                                               bool modified_only);

// Validate option values, numeric ranges, required inputs, and mutually exclusive flags.
std::vector<GuiValidationIssue> gui_validate_state(const GuiOptionState& state);
bool gui_has_validation_errors(const std::vector<GuiValidationIssue>& issues);

// Generate and parse exact hyperroute CLI arguments.
std::vector<std::string> gui_build_cli_args(const GuiOptionState& state);
std::string gui_quote_arg(std::string_view arg, GuiShellStyle shell);
std::string gui_format_cli_command(std::string_view binary,
                                   const std::vector<std::string>& args,
                                   GuiShellStyle shell = GuiShellStyle::Posix);
bool gui_split_command_line(std::string_view cmdline, std::vector<std::string>& out_tokens, std::string& error);
bool gui_parse_cli_args(const std::vector<std::string>& args,
                        GuiOptionState& out_state,
                        std::vector<std::string>& errors);

// Deterministic schema_version=1 JSON preset serialization and strict parsing.
std::string gui_serialize_preset_json(const GuiOptionState& state);
bool gui_parse_preset_json(std::string_view json_text, GuiOptionState& out_state, std::string& error);

}  // namespace kr
