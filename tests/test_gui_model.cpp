// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "kr/gui_options.hpp"
#include "kr/gui_theme.hpp"

namespace fs = std::filesystem;

namespace {

std::string read_repo_file(const std::string& rel) {
    const fs::path p = fs::path(KR_SOURCE_DIR) / rel;
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::set<std::string> extract_cli_parsed_options(const std::string& cli_src) {
    std::set<std::string> found;
    const std::regex pat(R"RE(\ba\s*==\s*"(--?[a-z][a-z0-9-]*)")RE");
    for (std::sregex_iterator it(cli_src.begin(), cli_src.end(), pat), end; it != end; ++it) {
        found.insert((*it)[1].str());
    }
    return found;
}

fs::path make_temp_dir(const std::string& suffix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / ("kr_gui_test_" + suffix + "_" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

}  // namespace

TEST_CASE("GUI option catalog covers 100% of CLI options with zero drift", "[gui_model]") {
    const std::string cli_src = read_repo_file("src/cli.cpp");
    const std::set<std::string> cli_flags = extract_cli_parsed_options(cli_src);
    const std::set<std::string> gui_flags = kr::gui_catalog_cli_flags();

    REQUIRE(cli_flags.size() >= 205);
    std::vector<std::string> missing;
    std::vector<std::string> extra;
    for (const auto& f : cli_flags) {
        if (!gui_flags.count(f)) missing.push_back(f);
    }
    for (const auto& f : gui_flags) {
        if (!cli_flags.count(f)) extra.push_back(f);
    }
    INFO("Missing from GUI: " << (missing.empty() ? "none" : missing.front()));
    INFO("Extra in GUI: " << (extra.empty() ? "none" : extra.front()));
    CHECK(missing.empty());
    CHECK(extra.empty());
    CHECK(gui_flags == cli_flags);

    // Every option has unique id, valid category, label, group, summary, and look-up works.
    std::set<std::string> ids;
    const auto& cat = kr::gui_option_catalog();
    for (const auto& spec : cat) {
        CHECK(!spec.id.empty());
        CHECK(ids.insert(spec.id).second);
        CHECK(!spec.flag.empty());
        CHECK(!spec.label.empty());
        CHECK(!spec.group.empty());
        CHECK(!spec.summary.empty());
        CHECK(!spec.help.empty());
        CHECK(kr::gui_find_option(spec.id) == &spec);
        CHECK(kr::gui_find_option_by_flag(spec.flag) == &spec);
        if (!spec.alias_flag.empty()) CHECK(kr::gui_find_option_by_flag(spec.alias_flag) == &spec);
        if (!spec.negate_flag.empty()) CHECK(kr::gui_find_option_by_flag(spec.negate_flag) == &spec);
        CHECK(std::string(kr::gui_option_type_label(spec.type)).size() > 0);
    }
    CHECK(kr::gui_find_option("no_such_option_xyz") == nullptr);
    CHECK(kr::gui_find_option_by_flag("--no-such-option-xyz") == nullptr);

    for (std::size_t i = 0; i < kr::kGuiCategoryCount; ++i) {
        const auto c = static_cast<kr::GuiCategory>(i);
        CHECK(std::string(kr::gui_category_label(c)).size() > 0);
        CHECK(std::string(kr::gui_category_short_label(c)).size() > 0);
        CHECK(std::string(kr::gui_category_description(c)).size() > 0);
    }
}

TEST_CASE("GUI conflict preview requires a separate JSON report", "[gui_model][conflict_preview]") {
    kr::GuiOptionState state;
    state.set_string("input", "test.dsn");
    state.set_string("output", "test.ses");
    state.set_string("preview_conflicts", "A");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("report", "test.kicad_pcb");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("report", "test.json");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("Local blocker repair keeps the order of the pad requests", "[gui_model][item236]") {
    const auto* spec = kr::gui_find_option_by_flag("--local-blocker-repair");
    REQUIRE(spec != nullptr);
    CHECK(spec->type == kr::GuiOptionType::RepeatableList);
    kr::GuiOptionState state;
    CHECK(kr::gui_build_cli_args(state).empty());
    const std::vector<std::string> args{"--local-blocker-repair", "A-1=VCC", "--local-blocker-repair", "A-1=GND"};
    std::vector<std::string> errors;
    REQUIRE(kr::gui_parse_cli_args(args, state, errors));
    CHECK(errors.empty());
    CHECK(kr::gui_build_cli_args(state) == args);
}

TEST_CASE("Prompt and NPU discovery need no route paths", "[gui_model]") {
    kr::GuiOptionState state;
    state.set_bool("ai_npus", true);
    CHECK(kr::gui_validate_state(state).empty());
    state.set_string("prompt", "5 V LED");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_bool("ai_npus", false);
    state.set_string("prompt_out", "project");
    state.set_string("prompt_edit", "prior");
    CHECK(kr::gui_validate_state(state).empty());
    state.set_string("input", "wrong.dsn");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("Job file is a standalone GUI option", "[gui_model][job_spec]") {
    kr::GuiOptionState state;
    state.set_string("job_file", "request.json");
    CHECK(kr::gui_validate_state(state).empty());
    CHECK(kr::gui_build_cli_args(state) == std::vector<std::string>{"--job-file", "request.json"});
    state.set_string("input", "board.dsn");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("Supply order needs a native board and a separate mode", "[gui_model][item459]") {
    kr::GuiOptionState state;
    state.set_string("supply_order", "order.json");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("pcb_in", "board.kicad_pcb");
    CHECK(kr::gui_validate_state(state).empty());
    const auto args = kr::gui_build_cli_args(state);
    CHECK(std::set<std::string>(args.begin(), args.end()) ==
          std::set<std::string>{"--pcb-in", "board.kicad_pcb", "--supply-order", "order.json"});
    state.set_string("dc_cases", "dc.json");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("GUI state mutations, presets, filtering, and fuzzy search", "[gui_model]") {
    kr::GuiOptionState st;
    CHECK(st.modified_count() == 0);
    CHECK(!st.is_modified("grid_um"));
    CHECK(!st.is_modified("nonexistent"));

    st.set_string("input", "board.dsn");
    st.set_string("output", "board.ses");
    st.set_bool("auto_planes", true);
    st.set_bool("wide_batch", false);
    st.set_tri("incremental", kr::GuiTriState::Off);
    st.set_int("threads", 8);
    st.set_double("grid_um", 50.0);
    st.add_list_item("plane", "GND:In1.Cu");
    st.add_list_item("plane", "  +3V3:In2.Cu  ");
    st.add_list_item("plane", "   ");  // ignored empty
    CHECK(st.value("plane").list_val.size() == 2);
    CHECK(st.value("plane").list_val[1] == "+3V3:In2.Cu");
    st.remove_list_item("plane", 99);  // out-of-range safe no-op
    st.remove_list_item("plane", 1);
    CHECK(st.value("plane").list_val.size() == 1);

    CHECK(st.is_modified("grid_um"));
    CHECK(st.is_modified("wide_batch"));
    CHECK(st.is_modified("incremental"));
    CHECK(st.modified_count() == 8);
    CHECK(st.modified_count_in_category(kr::GuiCategory::PowerPlanes) == 2);

    st.reset_option("grid_um");
    st.reset_option("nonexistent");
    CHECK(!st.is_modified("grid_um"));
    CHECK(st.modified_count() == 7);

    // Filtering: Basic vs Advanced vs Modified-only vs Search
    const auto basic_qs = kr::gui_filter_options(st, "", true, kr::GuiCategory::QuickStart, false, false);
    const auto adv_qs = kr::gui_filter_options(st, "", true, kr::GuiCategory::QuickStart, true, false);
    CHECK(adv_qs.size() > basic_qs.size());

    const auto mod_all = kr::gui_filter_options(st, "", false, kr::GuiCategory::QuickStart, true, true);
    CHECK(mod_all.size() == 7);

    // Substring & fuzzy search finds advanced options across categories
    const auto s_exact = kr::gui_filter_options(st, "--parallel-astar", true, kr::GuiCategory::QuickStart, false, false);
    REQUIRE(!s_exact.empty());
    CHECK(kr::gui_option_catalog()[s_exact.front().option_index].id == "parallel_astar");

    const auto s_fuzzy = kr::gui_filter_options(st, "plna", true, kr::GuiCategory::QuickStart, false, false);
    CHECK(!s_fuzzy.empty());

    const auto s_unit = kr::gui_filter_options(st, "MiB", true, kr::GuiCategory::QuickStart, false, false);
    REQUIRE(!s_unit.empty());
    CHECK(kr::gui_option_catalog()[s_unit.front().option_index].id == "max_scratch_mb");

    // Apply all 6 built-in presets
    for (const auto& preset : kr::gui_presets()) {
        CHECK(st.apply_preset(preset.id));
        CHECK(st.active_preset() == preset.id);
    }
    CHECK(!st.apply_preset("unknown_preset_name"));
}

TEST_CASE("The aperture check needs a plot folder and a board", "[gui_model][gerber]") {
    kr::GuiOptionState st;
    st.set_string("check_apertures", "part.kicad_pcb");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    st.set_string("inspect_gerber", "plots");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    st.set_string("inspect_gerber_html", "plot.html");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
}

TEST_CASE("The Gerber overlay needs a plot and a local page", "[gui_model][gerber]") {
    kr::GuiOptionState st;
    st.set_string("gerber_audit", "audit.json");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    st.set_string("inspect_gerber_html", "plot.html");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    st.set_string("inspect_gerber", "fab.zip");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    st.set_string("report", "out.json");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
}

TEST_CASE("Portfolio sessions need a direct route and a report", "[gui_model][item280]") {
    kr::GuiOptionState st;
    st.set_string("input", "board.dsn");
    st.set_string("output", "board.ses");
    st.set_bool("portfolio_pareto", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    st.set_int("portfolio", 4);
    st.set_string("report", "board.json");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
    const auto args = kr::gui_build_cli_args(st);
    CHECK(std::count(args.begin(), args.end(), "--portfolio-pareto") == 1);
    st.set_bool("checkpoint", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st)));
}

TEST_CASE("GUI validation catches bounds, format, required inputs, and conflicts", "[gui_model]") {
    // Default empty state warns about missing input/output but has no hard errors.
    kr::GuiOptionState st;
    auto issues = kr::gui_validate_state(st);
    CHECK(!kr::gui_has_validation_errors(issues));
    CHECK(!issues.empty());

    // Valid DSN -> SES route has zero issues.
    st.set_string("input", "board.dsn");
    st.set_string("output", "board.ses");
    issues = kr::gui_validate_state(st);
    CHECK(issues.empty());

    // Mutually exclusive flags & bounds
    st.set_bool("strict_sizes", true);
    st.set_string("fab_tier", "standard");
    st.set_bool("bus_lane_orders", true);
    st.set_int("portfolio", 4);
    st.set_string("record_wave", "w1.bin");
    st.set_string("replay_wave", "w2.bin");
    st.set_double("stitch_spacing_mm", 0.25);
    st.set_double("return_via_mm", 0.0);
    st.set_double("temp_rise_c", 200.0);
    st.set_int("place_rounds", 0);
    st.set_int("batch_size", 5000);
    st.set_string("fab_profile", "bogus_profile");
    st.add_list_item("plane", "GND_NO_COLON");
    st.add_list_item("net_current", "+5V_NO_COLON");
    st.add_list_item("class_width_um", "POWER=0");
    st.add_list_item("layer_cost", "In1.Cu:-2");
    st.add_list_item("finding_page", "1=page.txt");
    st.set_string("reroute_box", "bad_box");
    st.set_string("plan_report", "stages.json");
    st.set_string("reuse_variant", "pull");
    st.set_string("position_profile", "mm,all,board,normal,all,include,include");
    st.set_string("bom_revision", "C");
    st.set_string("pcb_out", "routed.kicad_pcb");
    st.set_bool("add_teardrops", true);
    st.add_list_item("guide_layer", "User.Drawings");
    st.set_bool("normalize_existing", true);
    st.set_bool("place_only", true);
    st.set_string("bypass_loops", "loops.json");

    issues = kr::gui_validate_state(st);
    CHECK(kr::gui_has_validation_errors(issues));
    CHECK(issues.size() >= 18);

    // Standalone rules & alias checks
    kr::GuiOptionState st2;
    st2.set_string("doctor", "json");
    CHECK(!kr::gui_has_validation_errors(kr::gui_validate_state(st2)));
    st2.set_bool("verbose", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st2)));

    kr::GuiOptionState st3;
    st3.set_string("input", "board.dsn");
    st3.set_string("output", "board.dsn");
    st3.set_string("report", "board.dsn");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st3)));

    kr::GuiOptionState st4;
    st4.set_string("live_board", "board.dsn");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st4)));

    kr::GuiOptionState st5;
    st5.set_bool("audit_board", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st5)));
    st5.set_string("pcb_in", "board.kicad_pcb");
    st5.set_string("pcb_out", "board.kicad_pcb");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st5)));

    kr::GuiOptionState pairs;
    std::vector<std::string> pair_errors;
    const std::vector<std::string> pair_args{"--list-diff-pairs", "--", "-board.kicad_pcb"};
    REQUIRE(kr::gui_parse_cli_args(pair_args, pairs, pair_errors));
    CHECK(kr::gui_build_cli_args(pairs) == pair_args);
    CHECK(!kr::gui_has_validation_errors(kr::gui_validate_state(pairs)));
    pairs.set_bool("verbose", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(pairs)));

    kr::GuiOptionState st6;
    st6.set_string("board_facts", "board.kicad_pcb");
    CHECK(!kr::gui_has_validation_errors(kr::gui_validate_state(st6)));
    st6.set_bool("verbose", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st6)));

    kr::GuiOptionState st7;
    st7.set_bool("preflight", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st7)));
    st7.set_string("input", "board.kicad_pcb");
    CHECK(!kr::gui_has_validation_errors(kr::gui_validate_state(st7)));

    kr::GuiOptionState st8;
    st8.set_int("wave_index", 3);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st8)));

    kr::GuiOptionState st9;
    st9.set_string("fab_profile", "jlcpcb_2l_standard");
    st9.set_string("fab_limits_file", "shop_limits.json");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(st9)));
    st9.set_string("fab_profile", "");
    CHECK(!kr::gui_has_validation_errors(kr::gui_validate_state(st9)));
}

TEST_CASE("GUI CLI argument generation, quoting, parsing, and JSON presets round-trip", "[gui_model]") {
    kr::GuiOptionState st;
    st.set_string("input", "my board.dsn");
    st.set_string("output", "out/my board.ses");
    st.set_bool("wide_batch", false);
    st.set_bool("escape_planner", false);
    st.set_bool("auto_planes", true);
    st.set_bool("verbose", true);
    st.set_tri("incremental", kr::GuiTriState::On);
    st.set_int("threads", 4);
    st.set_double("grid_um", 25.5);
    st.set_string("fab_profile", "jlcpcb_4l_standard");
    st.add_list_item("plane", "GND:In1.Cu");
    st.add_list_item("plane", "+3V3:In2.Cu");

    const auto args = kr::gui_build_cli_args(st);
    const std::string cmd_posix = kr::gui_format_cli_command("hyperroute", args, kr::GuiShellStyle::Posix);
    const std::string cmd_ps = kr::gui_format_cli_command("hyperroute", args, kr::GuiShellStyle::PowerShell);
    const std::string cmd_cmd = kr::gui_format_cli_command("hyperroute.exe", args, kr::GuiShellStyle::Cmd);

    CHECK(cmd_posix.find("'my board.dsn'") != std::string::npos);
    CHECK(cmd_ps.find("'my board.dsn'") != std::string::npos);
    CHECK(cmd_cmd.find("\"my board.dsn\"") != std::string::npos);
    CHECK(cmd_posix.find("--no-wide-batch") != std::string::npos);
    CHECK(cmd_posix.find("--no-escape-planner") != std::string::npos);
    CHECK(cmd_posix.find("--incremental") != std::string::npos);
    CHECK(cmd_posix.find("--grid-um 25.5") != std::string::npos);

    // Split & parse round-trip
    std::vector<std::string> tokens;
    std::string split_err;
    REQUIRE(kr::gui_split_command_line(cmd_posix, tokens, split_err));
    kr::GuiOptionState parsed;
    std::vector<std::string> parse_errs;
    REQUIRE(kr::gui_parse_cli_args(tokens, parsed, parse_errs));
    CHECK(parse_errs.empty());
    CHECK(kr::gui_build_cli_args(parsed) == args);

    // Special forms: --doctor=json, --live=8080, --board-facts -- file.kicad_pcb, -v, -h
    {
        kr::GuiOptionState sp;
        std::vector<std::string> errs;
        REQUIRE(kr::gui_parse_cli_args({"--doctor=json"}, sp, errs));
        CHECK(kr::gui_build_cli_args(sp) == std::vector<std::string>{"--doctor=json"});

        REQUIRE(kr::gui_parse_cli_args({"--doctor"}, sp, errs));
        CHECK(kr::gui_build_cli_args(sp) == std::vector<std::string>{"--doctor"});

        REQUIRE(kr::gui_parse_cli_args({"--live=8123", "-v", "--no-incremental", "--no-pass-rollback"}, sp, errs));
        CHECK(sp.value("live").bool_val);
        CHECK(sp.value("live_port").int_val == 8123);
        CHECK(sp.value("verbose").bool_val);
        CHECK(sp.value("incremental").tri_val == kr::GuiTriState::Off);
        CHECK_FALSE(sp.value("pass_rollback").bool_val);
        CHECK(kr::gui_build_cli_args(sp) ==
              std::vector<std::string>{"--verbose", "--no-incremental", "--no-pass-rollback", "--live", "--live-port",
                                       "8123"});

        REQUIRE(kr::gui_parse_cli_args({"--board-facts", "--", "board.kicad_pcb"}, sp, errs));
        CHECK(kr::gui_build_cli_args(sp) == std::vector<std::string>{"--board-facts", "board.kicad_pcb"});
    }

    // Command line error cases
    CHECK(!kr::gui_split_command_line("hyperroute --input 'unterminated", tokens, split_err));
    CHECK(!kr::gui_parse_cli_args({"--unknown-flag"}, parsed, parse_errs));
    CHECK(!kr::gui_parse_cli_args({"--live=99999"}, parsed, parse_errs));
    CHECK(!kr::gui_parse_cli_args({"--threads", "abc"}, parsed, parse_errs));
    CHECK(!kr::gui_parse_cli_args({"--grid-um", "nan"}, parsed, parse_errs));
    CHECK(!kr::gui_parse_cli_args({"--input"}, parsed, parse_errs));
    CHECK(!kr::gui_parse_cli_args({"--board-facts"}, parsed, parse_errs));
    CHECK(!kr::gui_parse_cli_args({"--plane"}, parsed, parse_errs));

    // JSON preset round-trip + strict rejection
    const std::string json = kr::gui_serialize_preset_json(st);
    kr::GuiOptionState from_json;
    std::string jerr;
    REQUIRE(kr::gui_parse_preset_json(json, from_json, jerr));
    CHECK(kr::gui_build_cli_args(from_json) == args);

    CHECK(!kr::gui_parse_preset_json("[]", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 99, \"options\": {}}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"options\": {}}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 1, \"extra\": 1}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 1, \"options\": {\"bogus\": true}}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 1, \"options\": {\"threads\": 1.5}}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 1, \"options\": {\"auto_planes\": 1}}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 1, \"options\": {\"incremental\": \"bad\"}}", from_json, jerr));
    CHECK(!kr::gui_parse_preset_json("{\"schema_version\": 1, \"options\": {\"plane\": [123]}}", from_json, jerr));
}

TEST_CASE("GUI Dark and Light themes satisfy WCAG AA (>= 4.5:1) contrast and preferences persist", "[gui_theme]") {
    for (kr::GuiThemeId tid : {kr::GuiThemeId::Dark, kr::GuiThemeId::Light}) {
        const kr::GuiThemeTokens t = kr::gui_theme_tokens(tid);
        INFO("Theme: " << t.name);

        CHECK(kr::gui_contrast_ratio(t.text_primary, t.canvas_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_primary, t.card_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_primary, t.sidebar_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_secondary, t.canvas_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_secondary, t.card_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_muted, t.card_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_code, t.code_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_on_accent, t.accent_primary) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_on_accent, t.accent_primary_hover) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.accent_subtle_fg, t.accent_subtle_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.accent_secondary_fg, t.accent_secondary_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.status_ok_fg, t.status_ok_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.status_warn_fg, t.status_warn_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.status_error_fg, t.status_error_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.status_info_fg, t.status_info_bg) >= 4.5);
    }

    // Color helpers & theme mode resolution
    const auto c = kr::GuiColor::from_hex("#2563EB");
    CHECK(c.hex() == "#2563EB");
    const auto c8 = kr::GuiColor::from_hex("#11223380");
    CHECK(c8.a == Catch::Approx(128.0f / 255.0f).margin(0.01f));
    CHECK(kr::GuiColor::from_hex("aabbcc").hex() == "#AABBCC");
    CHECK(kr::GuiColor::from_hex("invalid").hex() == "#000000");
    CHECK(kr::GuiColor::from_hex("#ZZZZZZ").hex() == "#000000");
    CHECK(kr::GuiColor::from_hex("#112233ZZ").hex() == "#000000");

    CHECK(kr::gui_resolve_theme(kr::GuiThemeMode::Dark, kr::GuiThemeId::Light) == kr::GuiThemeId::Dark);
    CHECK(kr::gui_resolve_theme(kr::GuiThemeMode::Light, kr::GuiThemeId::Dark) == kr::GuiThemeId::Light);
    CHECK(kr::gui_resolve_theme(kr::GuiThemeMode::System, kr::GuiThemeId::Light) == kr::GuiThemeId::Light);
    CHECK(kr::gui_resolve_theme(kr::GuiThemeMode::System, kr::GuiThemeId::Dark) == kr::GuiThemeId::Dark);
    (void)kr::gui_detect_system_theme();

    kr::GuiThemeMode mode = kr::GuiThemeMode::Dark;
    CHECK(kr::gui_parse_theme_mode("LIGHT", mode));
    CHECK(mode == kr::GuiThemeMode::Light);
    CHECK(kr::gui_parse_theme_mode("auto", mode));
    CHECK(mode == kr::GuiThemeMode::System);
    CHECK(kr::gui_parse_theme_mode("dark", mode));
    CHECK(mode == kr::GuiThemeMode::Dark);
    CHECK(!kr::gui_parse_theme_mode("sepia", mode));
    CHECK(std::string(kr::gui_theme_mode_label(kr::GuiThemeMode::Dark)) == "dark");
    CHECK(std::string(kr::gui_theme_mode_label(kr::GuiThemeMode::Light)) == "light");
    CHECK(std::string(kr::gui_theme_mode_label(kr::GuiThemeMode::System)) == "system");
    CHECK(std::string(kr::gui_theme_id_label(kr::GuiThemeId::Dark)) == "dark");
    CHECK(std::string(kr::gui_theme_id_label(kr::GuiThemeId::Light)) == "light");

    // User preferences JSON & file persistence (including escaping special characters and ui_zoom)
    kr::GuiUserPrefs prefs;
    prefs.theme_mode = kr::GuiThemeMode::Light;
    prefs.show_advanced = true;
    prefs.onboarding = R"({"completed":true})";
    prefs.ui_zoom = 1.35f;
    prefs.router_binary = "C:\\bin\\hyper\"route\t\n\r\b\f\x01";
    kr::gui_prefs_record_recent(prefs.recent_inputs, "", 3);
    kr::gui_prefs_record_recent(prefs.recent_inputs, "a.dsn", 3);
    kr::gui_prefs_record_recent(prefs.recent_inputs, "b.dsn", 3);
    kr::gui_prefs_record_recent(prefs.recent_inputs, "a.dsn", 3);
    kr::gui_prefs_record_recent(prefs.recent_inputs, "c.dsn", 3);
    kr::gui_prefs_record_recent(prefs.recent_inputs, "d.dsn", 3);
    REQUIRE(prefs.recent_inputs == std::vector<std::string>{"d.dsn", "c.dsn", "a.dsn"});
    kr::gui_prefs_record_recent(prefs.recent_presets, "preset.json", 3);
    kr::gui_prefs_record_recent(prefs.recent_presets, "preset2.json", 3);

    const fs::path tmp = make_temp_dir("prefs");
    const std::string pfile = (tmp / "sub" / "gui_prefs.json").string();
    std::string err;
    REQUIRE(kr::save_gui_user_prefs(pfile, prefs, err));
    // Re-save over existing file exercises atomic replacement path.
    REQUIRE(kr::save_gui_user_prefs(pfile, prefs, err));

    kr::GuiUserPrefs loaded;
    REQUIRE(kr::load_gui_user_prefs(pfile, loaded, err));
    CHECK(loaded.theme_mode == kr::GuiThemeMode::Light);
    CHECK(loaded.show_advanced == true);
    CHECK(loaded.ui_zoom == Catch::Approx(1.35f).margin(0.001f));
    CHECK(loaded.router_binary == prefs.router_binary);
    CHECK(loaded.onboarding == prefs.onboarding);
    CHECK(loaded.recent_inputs == prefs.recent_inputs);
    CHECK(loaded.recent_presets == prefs.recent_presets);

    // Backward compatibility: older preferences JSON without ui_zoom defaults cleanly to 1.00.
    kr::GuiUserPrefs legacy;
    REQUIRE(kr::parse_gui_user_prefs_json(
        "{\"schema_version\": 1, \"theme_mode\": \"dark\", \"show_advanced\": false}", legacy, err));
    CHECK(legacy.ui_zoom == Catch::Approx(kr::kGuiZoomDefault).margin(0.001f));

    // Out-of-bounds positive ui_zoom in JSON clamps safely to [0.75, 2.50].
    REQUIRE(kr::parse_gui_user_prefs_json("{\"schema_version\": 1, \"ui_zoom\": 9.0}", legacy, err));
    CHECK(legacy.ui_zoom == Catch::Approx(kr::kGuiZoomMax).margin(0.001f));
    REQUIRE(kr::parse_gui_user_prefs_json("{\"schema_version\": 1, \"ui_zoom\": 0.2}", legacy, err));
    CHECK(legacy.ui_zoom == Catch::Approx(kr::kGuiZoomMin).margin(0.001f));

    CHECK(!kr::load_gui_user_prefs((tmp / "missing.json").string(), loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("[]", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{bad", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"schema_version\": 2}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"theme_mode\": \"neon\"}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"show_advanced\": 1}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"ui_zoom\": \"125%\"}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"ui_zoom\": 0}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"ui_zoom\": -1.0}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"router_binary\": 1}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"recent_inputs\": 1}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"recent_inputs\": [1]}", loaded, err));
    CHECK(!kr::parse_gui_user_prefs_json("{\"unknown_field\": 1}", loaded, err));
    CHECK(!kr::gui_default_prefs_path().empty());

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

TEST_CASE("GUI zoom clamping, stepping, formatting, and parsing", "[gui_theme]") {
    CHECK(kr::gui_clamp_zoom(1.0f) == Catch::Approx(1.0f));
    CHECK(kr::gui_clamp_zoom(0.1f) == Catch::Approx(kr::kGuiZoomMin));
    CHECK(kr::gui_clamp_zoom(5.0f) == Catch::Approx(kr::kGuiZoomMax));
    CHECK(kr::gui_clamp_zoom(std::numeric_limits<float>::quiet_NaN()) == Catch::Approx(kr::kGuiZoomDefault));
    CHECK(kr::gui_clamp_zoom(std::numeric_limits<float>::infinity()) == Catch::Approx(kr::kGuiZoomDefault));

    // Step down to min and back up cleanly hits 1.00.
    float z = 1.0f;
    z = kr::gui_step_zoom(z, -1);
    CHECK(kr::gui_zoom_percent(z) == 90);
    z = kr::gui_step_zoom(z, -1);
    CHECK(kr::gui_zoom_percent(z) == 80);
    z = kr::gui_step_zoom(z, -1);
    CHECK(kr::gui_zoom_percent(z) == 75);
    z = kr::gui_step_zoom(z, -1);
    CHECK(kr::gui_zoom_percent(z) == 75);
    z = kr::gui_step_zoom(z, +1);
    CHECK(kr::gui_zoom_percent(z) == 80);
    z = kr::gui_step_zoom(z, +2);
    CHECK(kr::gui_zoom_percent(z) == 100);
    CHECK(kr::gui_zoom_percent(kr::gui_step_zoom(1.0f, 0)) == 100);
    CHECK(kr::gui_zoom_percent(kr::gui_step_zoom(1.25f, +1)) == 130);
    CHECK(kr::gui_zoom_percent(kr::gui_step_zoom(1.25f, -1)) == 120);
    CHECK(kr::gui_zoom_percent(kr::gui_step_zoom(2.40f, +5)) == 250);

    float parsed = 0.0f;
    CHECK(kr::gui_parse_zoom("1.25", parsed));
    CHECK(kr::gui_zoom_percent(parsed) == 125);
    CHECK(kr::gui_parse_zoom(" 150% ", parsed));
    CHECK(kr::gui_zoom_percent(parsed) == 150);
    CHECK_FALSE(kr::gui_parse_zoom("99", parsed));
    CHECK(kr::gui_parse_zoom("75%", parsed));
    CHECK(kr::gui_zoom_percent(parsed) == 75);
    CHECK(kr::gui_parse_zoom("2.5", parsed));
    CHECK(kr::gui_zoom_percent(parsed) == 250);

    CHECK(!kr::gui_parse_zoom("", parsed));
    CHECK(!kr::gui_parse_zoom("   ", parsed));
    CHECK(!kr::gui_parse_zoom("%", parsed));
    CHECK(!kr::gui_parse_zoom("abc", parsed));
    CHECK(!kr::gui_parse_zoom("0", parsed));
    CHECK(!kr::gui_parse_zoom("-1.0", parsed));
    CHECK(!kr::gui_parse_zoom("0.5", parsed));
    CHECK(!kr::gui_parse_zoom("3.0", parsed));
    CHECK(!kr::gui_parse_zoom("300%", parsed));
    CHECK(!kr::gui_parse_zoom("1.2x", parsed));
}

TEST_CASE("Studio output requires an independent render and bounded PNG", "[gui_model]") {
    kr::GuiOptionState state;
    state.set_string("studio_render", "board.kicad_pcb");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("output", "image.png");
    CHECK(kr::gui_validate_state(state).empty());
    CHECK(kr::gui_build_cli_args(state) == std::vector<std::string>{"--studio-render", "board.kicad_pcb",
                                                                   "--output", "image.png"});
    state.set_string("output", "image.PNG");
    CHECK(kr::gui_validate_state(state).empty());
    state.set_string("output", "image.jpg");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("output", "image.PnG");
    CHECK(kr::gui_validate_state(state).empty());
    state.set_int("width", 4096);
    state.set_int("height", 4096);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_int("height", 1024);
    state.set_string("input", "board.dsn");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("GUI presets retain the project profile and layer overrides", "[gui_model][item909]") {
    kr::GuiOptionState state;
    state.set_string("input", "test.dsn");
    state.set_string("output", "test.ses");
    state.set_string("router_profile", "board.router.json");
    state.set_list("layer_dir", {"F.Cu=45", "B.Cu=135"});
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    kr::GuiOptionState saved;
    std::string error;
    REQUIRE(kr::gui_parse_preset_json(kr::gui_serialize_preset_json(state), saved, error));
    CHECK(saved.value("layer_dir").list_val == state.value("layer_dir").list_val);
    CHECK(saved.value("router_profile").str_val == "board.router.json");
    const auto args = kr::gui_build_cli_args(saved);
    CHECK(std::count(args.begin(), args.end(), "--layer-dir") == 2);
    CHECK(std::count(args.begin(), args.end(), "--router-profile") == 1);
    state.add_list_item("layer_dir", "In0.Cu=H");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("SRJ files form a standalone GUI route with an optional thread count", "[gui_model][srj]") {
    kr::GuiOptionState state;
    std::vector<std::string> errors;
    const std::vector<std::string> args{"--srj-in", "a.srj", "--srj-out", "b.json", "--threads", "4"};
    REQUIRE(kr::gui_parse_cli_args(args, state, errors));
    CHECK(kr::gui_build_cli_args(state) == args);
    CHECK(kr::gui_validate_state(state).empty());
    state.set_string("srj_out", "a.srj");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("srj_out", "b.srj");
    state.set_string("input", "other.dsn");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("srj_in", "");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("Teardrop settings validate before the desktop starts the CLI", "[862][gui_model]") {
    kr::GuiOptionState state;
    state.set_string("input", "test.dsn");
    state.set_string("output", "test.ses");
    state.set_string("pcb_in", "test.kicad_pcb");
    state.set_string("pcb_out", "result.kicad_pcb");
    state.set_string("teardrop_style", "arc");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_bool("add_teardrops", true);
    state.set_string("teardrop_options", "curved_edges=yes");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    const auto args = kr::gui_build_cli_args(state);
    CHECK(std::count(args.begin(), args.end(), "--teardrop-style") == 1);
    state.set_string("teardrop_style", "bad");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}

TEST_CASE("Studio settings round trip without routing options", "[873][gui_model]") {
    kr::GuiOptionState state;
    state.set_string("stage", "sweep");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("studio_render", "photo.kicad_pcb");
    state.set_string("output", "photo.EXR");
    state.set_string("finish", "silver");
    state.set_string("mask_color", "blue");
    state.set_string("tone_map", "aces");
    state.set_string("denoise", "oidn");
    state.set_string("studio_device", "cpu");
    state.set_double("focus_x", 0);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_double("focus_y", .75);
    state.set_double("orbit_pitch", 23);
    state.set_double("orbit_yaw", -90);
    state.set_double("pan_x", .25);
    state.set_double("pan_y", -.25);
    state.set_double("studio_zoom", 1.5);
    state.set_int("threads", 4);
    CHECK(kr::gui_validate_state(state).empty());
    auto args = kr::gui_build_cli_args(state);
    for (auto flag : {"--studio-render", "--stage", "--finish", "--mask-color", "--tone-map",
                      "--denoise", "--studio-device", "--threads", "--output", "--orbit-pitch", "--orbit-yaw",
                      "--focus-x", "--focus-y", "--studio-zoom", "--pan-x", "--pan-y"})
        REQUIRE(std::count(args.begin(), args.end(), flag) == 1);
    kr::GuiOptionState restored;
    std::vector<std::string> error;
    REQUIRE(kr::gui_parse_cli_args(args, restored, error));
    CHECK(kr::gui_build_cli_args(restored) == args);
}

TEST_CASE("The placement prior needs an active routing search", "[856][gui_model]") {
    kr::GuiOptionState state;
    state.set_string("pcb_in", "board.kicad_pcb");
    state.set_string("place", "all");
    state.set_string("closure_prior", "counts.json");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_bool("place_closure", true);
    state.set_bool("place_only", true);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_bool("place_only", false);
    const auto args = kr::gui_build_cli_args(state);
    CHECK(std::find(args.begin(), args.end(), "--place-closure") != args.end());
}
