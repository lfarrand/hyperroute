// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sync_sch_pcb_workflow.hpp"

#include "gui_runner.hpp"
#include "kr/board_input.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <fstream>
#include <random>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Files = std::map<std::string, std::string>;
using detail::JsonValue;

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

std::string read_file(const fs::path& path) {
    check(fs::is_regular_file(path) && !fs::is_symlink(path), "Invalid sync input " + path.string());
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    std::string bytes(fs::file_size(path), '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

void write_file(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << bytes;
    out.close();
}

struct PrivateCopy {
    fs::path dir;
    bool keep = false;

    explicit PrivateCopy(const fs::path& parent = fs::temp_directory_path())
        : dir(parent / ("kr-sync-" + std::to_string(std::random_device{}()))) {
        check(fs::create_directory(dir), "Cannot create a private sync directory.");
    }
    void populate(const Files& files) const {
        for (const auto& [name, text] : files) write_file(dir / name, text);
    }
    ~PrivateCopy() {
        std::error_code ec;
        if (!keep) fs::remove_all(dir, ec);
    }
};

// Do not let the path-first and reference-fallback lookups in item 400
// silently select two different symbols. Check the final mapping again
// after extraction, including edits that the reverse writer cannot express.
std::vector<SyncViewLink> match(const ExtractedSchematicNetlist& sch, const KiCadPcb& pcb,
                                bool final) {
    std::map<std::string, const KiCadFootprint*> refs, paths;
    std::set<std::string> symbols, instances, used;
    for (const auto& fp : pcb.footprints) {
        check(!fp.reference.empty() && refs.emplace(fp.reference, &fp).second,
              "Ambiguous PCB reference " + fp.reference);
        const auto& node = pcb.root.items.at(fp.top_level_index);
        if (const auto* path = node.find("path")) {
            check(paths.emplace(path->atom_at(1), &fp).second, "Ambiguous PCB path " + path->atom_at(1));
        }
    }

    std::vector<SyncViewLink> links;
    for (const auto& c : sch.components) {
        check(!c.uuid.empty() && !c.reference.empty() && symbols.insert(c.reference).second &&
              instances.insert(c.path).second, "Ambiguous symbol " + c.reference);
        const auto* fp = paths.contains(c.path) ? paths.at(c.path) : nullptr;
        if (refs.contains(c.reference)) {
            check(!fp || fp == refs.at(c.reference), "Conflicting path and reference " + c.reference);
            fp = refs.at(c.reference);
        }
        check(!fp || used.insert(fp->reference).second, "Repeated footprint link " + c.reference);
        check(!final || (fp && fp->reference == c.reference && fp->value == c.value &&
                         (c.footprint.empty() || fp->library_id == c.footprint)),
              "Incomplete footprint sync " + c.reference);
        std::map<std::string, std::string> pads;
        if (fp) {
            for (const auto& pad : fp->pads) {
                if (pad.pad_number.empty() && pad.net_name.empty()) continue;
                check(pads.emplace(pad.pad_number, pad.net_name).second,
                      "Ambiguous pad " + fp->reference + "." + pad.pad_number);
            }
        }
        const auto& ref = fp ? fp->reference : c.reference;
        links.push_back({c.sheetfile, c.path, c.uuid, c.reference, {}, {}, ref, {}, {}});
        std::set<std::string> pins;
        for (const auto& pin : c.pins) {
            check(!pin.number.empty() && pins.insert(pin.number).second, "Ambiguous pin " + c.reference);
            check(!fp || pads.contains(pin.number), "Missing pad " + ref + "." + pin.number);
            const auto& net = fp ? pads.at(pin.number) : pin.net_name;
            check(!final || net == pin.net_name, "Incomplete net sync " + ref + "." + pin.number);
            links.push_back({c.sheetfile, c.path, c.uuid, c.reference, pin.number, pin.net_name,
                             ref, pin.number, net});
        }
        check(!fp || pads.size() == pins.size(), "Unlinked pad on " + ref);
    }
    check(used.size() == pcb.footprints.size(), "A footprint has no schematic link.");
    return links;
}

// Compare the actual spans, including whitespace, and allow only the net
// token substitutions in the reviewed rename list.
std::vector<std::string> copper(const KiCadPcb& pcb, const std::vector<SyncNetRename>& renames) {
    std::vector<std::string> result;
    for (const auto& item : pcb.root.items) {
        if (!item.is_list) continue;
        const auto& kind = item.head();
        if (kind != "segment" && kind != "via" && kind != "arc" && kind != "zone") continue;
        auto bytes = pcb.raw_text.substr(item.byte_start, item.byte_end - item.byte_start);
        if (auto* net = item.find(pcb.uses_named_nets ? "net" : "net_name")) {
            const auto& token = net->items.at(1);
            for (const auto& rename : renames) {
                if (token.atom == rename.old_name) {
                    bytes.replace(token.byte_start - item.byte_start, token.byte_end - token.byte_start,
                                  quote_kicad_string(rename.new_name));
                    break;
                }
            }
        }
        result.push_back(std::move(bytes));
    }
    return result;
}

void run_tool(const std::string& program, const std::vector<std::string>& args, const fs::path& dir) {
    GuiProcessRunner process;
    if (process.start(program, args, dir.string())) {
        while (process.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto result = process.snapshot();
    if (result.status != GuiRunStatus::Finished || result.exit_code != 0) {
        std::string message = program + " failed. " + result.status_detail;
        for (const auto& line : result.lines) message += "\n" + line;
        throw std::runtime_error(message);
    }
}

const std::vector<JsonValue>& array(const JsonValue& row, const char* key) {
    const auto& field = row.obj_val.at(key);
    check(field.kind == JsonValue::Kind::Array, std::string("Invalid report field ") + key);
    return field.arr_val;
}

void verify(const fs::path& dir, const std::string& root, const std::string& pcb, const SyncChecks& tools) {
    const auto run = tools.run ? tools.run : run_tool;
    const auto report = [&](const std::string& file) {
        JsonValue json;
        std::string error;
        const auto bytes = read_file(dir / file);
        if (!detail::StrictJsonParser(bytes).parse(json, error)) throw std::runtime_error(error);
        return json;
    };
    const auto kicad = [&](const std::string& source, std::vector<std::string> args) {
        const auto file = source + ".json";
        args.insert(args.end(), {"--format", "json", "--output", file, source});
        run(tools.kicad_cli, args, dir);
        auto json = report(file);
        check(json.obj_val.at("source").str_val == source &&
              json.obj_val.at("kicad_version").str_val == "10.0.9", "Wrong KiCad report " + file);
        return json;
    };
    const auto erc = kicad(root, {"sch", "erc", "--severity-error"});
    check(!array(erc, "sheets").empty(), "Missing ERC sheet results.");
    for (const auto& sheet : array(erc, "sheets")) {
        check(array(sheet, "violations").empty(), "ERC errors in " + root);
    }
    const auto drc = kicad(pcb, {"pcb", "drc", "--schematic-parity", "--severity-all"});
    check(array(drc, "schematic_parity").empty(), "KiCad schematic parity failed.");
    for (const auto* key : {"violations", "unconnected_items"}) {
        for (const auto& entry : array(drc, key)) {
            const auto& severity = entry.obj_val.at("severity").str_val;
            check(severity == "warning" || severity == "exclusion", "PCB rule error in " + pcb);
        }
    }

    // Item 310 permits explained differences at exit code zero. Require
    // agreement here, even for those differences.
    run(tools.python, {fs::absolute(tools.netlist_check).string(), pcb, "--kicad-cli", tools.kicad_cli,
                       "--json", "netlist.json"}, dir);
    const auto netlist = report("netlist.json");
    const auto& boards = array(netlist, "boards");
    check(netlist.obj_val.at("tool").str_val == "klayout" && boards.size() == 1 &&
          boards.front().obj_val.at("board").str_val == fs::path(pcb).stem().string(),
          "Wrong independent netlist report.");
    const auto& row = boards.front();
    check(!row.obj_val.contains("error") && array(row, "opens").empty() && array(row, "shorts").empty() &&
          array(row, "no_copper").empty() && array(row.obj_val.at("kicad"), "differences").empty(),
          "Independent netlist check failed.");
}

}  // namespace

void check_private_board(const std::string& pcb, const std::string& sheet, const std::string& kicad_cli) {
    PrivateCopy copy;
    copy.populate({{"board.kicad_pcb", pcb}, {"board.kicad_sch", sheet}});
    run_tool(kicad_cli, {"pcb", "drc", "--schematic-parity", "--severity-all", "--format", "json",
                         "--output", "drc.json", "board.kicad_pcb"}, copy.dir);
    JsonValue report;
    std::string error;
    const auto bytes = read_file(copy.dir / "drc.json");
    check(detail::StrictJsonParser(bytes).parse(report, error), "Invalid DRC report.");
    check(report.obj_val.at("source").str_val == "board.kicad_pcb" &&
          report.obj_val.at("kicad_version").str_val == "10.0.9", "Wrong KiCad board or version.");
    for (const auto* key : {"violations", "unconnected_items", "schematic_parity"})
        check(array(report, key).empty(), std::string("KiCad found ") + key);
}

SyncSchPcbWorkflow::SyncSchPcbWorkflow(SyncCommand command, const fs::path& root_sheet,
                                       const BoardSyncOptions& options)
    : dir_(fs::canonical(fs::absolute(root_sheet).parent_path())), root_(root_sheet.filename().string()),
      pcb_(root_sheet.filename().replace_extension(".kicad_pcb").string()) {
    check(root_sheet.extension() == ".kicad_sch", "Select the root schematic.");
    for (const auto& file : extract_schematic_netlist_file((dir_ / root_).string()).loaded_sheets) {
        const auto path = dir_ / file;
        check(fs::path(file).extension() == ".kicad_sch" && fs::canonical(path) == path,
              "Sheet must be a local project file " + file);
        before_[file] = read_file(path);
    }
    for (const auto* ext : {".kicad_pro", ".kicad_dru"}) {
        const auto name = fs::path(root_).replace_extension(ext).string();
        if (fs::exists(dir_ / name)) before_[name] = read_file(dir_ / name);
    }
    before_[pcb_] = read_file(dir_ / pcb_);
    after_ = before_;
    const auto sch = extract_schematic_netlist_memory(root_, before_);
    const auto pcb = read_kicad_pcb(before_.at(pcb_));
    links_ = match(sch, pcb, false);
    if (command == SyncCommand::SchematicToPcb) {
        report_ = sync_schematic_to_pcb(sch, pcb, options);
        after_[pcb_] = report_.updated_pcb_text;
    } else {
        check(command == SyncCommand::PcbToSchematic, "Invalid sync command.");
        PrivateCopy copy;
        copy.populate(before_);
        report_ = sync_pcb_to_schematic(pcb, (copy.dir / root_).string());
        for (const auto& edit : report_.updated_sheets) after_.at(edit.sheet_file) = edit.updated_text;
    }
    const auto candidate = read_kicad_pcb(after_.at(pcb_));
    match(extract_schematic_netlist_memory(root_, after_), candidate, true);
    check(copper(pcb, command == SyncCommand::SchematicToPcb ? report_.renamed_nets :
                 std::vector<SyncNetRename>{}) == copper(candidate, {}), "Sync changed unrelated copper.");

    // Item 400 can also repair sheet, path or property metadata without
    // including the footprint in its modification list.
    std::set<std::string> changed;
    for (const auto& edit : report_.modified_footprints) changed.insert(edit.path);
    for (const auto& add : report_.added_footprints) changed.insert(add.path);
    if (command == SyncCommand::SchematicToPcb) {
        for (const auto& c : sch.components) {
            if (changed.contains(c.path)) continue;
            const auto& a = *pcb.find_footprint(c.reference);
            const auto& b = *candidate.find_footprint(c.reference);
            if (pcb.raw_text.compare(a.byte_start, a.byte_end - a.byte_start, candidate.raw_text,
                                     b.byte_start, b.byte_end - b.byte_start) != 0) {
                report_.modified_footprints.push_back({a.reference, b.reference, a.value, b.value,
                                                       a.library_id, b.library_id, c.path, {}});
                changed.insert(c.path);
            }
        }
    }
    std::erase_if(links_, [&](const auto& link) { return !changed.contains(link.symbol_path); });
}

void SyncSchPcbWorkflow::check_sources(const Files& expected) const {
    for (const auto& [name, bytes] : expected) {
        const auto path = dir_ / name;
        check(fs::canonical(path) == path && input_sha256(read_file(path)) == input_sha256(bytes),
              "Stale sync preview for " + name);
    }
    for (const auto* ext : {".kicad_pro", ".kicad_dru"}) {
        const auto name = fs::path(root_).replace_extension(ext).string();
        check(expected.contains(name) || !fs::exists(dir_ / name), "New project rules " + name);
    }
}

void SyncSchPcbWorkflow::replace(const Files& from, const Files& to, const AfterReplace& after_replace) {
    // Replace only changed files. Stage both byte images on the same volume
    // before the first rename. Never move an original out of the way first.
    PrivateCopy stage(dir_);
    std::vector<std::string> edits;
    for (const auto& [name, bytes] : to) {
        if (from.at(name) == bytes) continue;
        edits.push_back(name);
        write_file(stage.dir / "new" / name, bytes);
        write_file(stage.dir / "old" / name, from.at(name));
    }
    check_sources(from);
    std::size_t done = 0;
    try {
        for (const auto& name : edits) {
            const auto target = dir_ / name;
            check(read_file(target) == from.at(name), "Changed during sync " + name);
            fs::rename(stage.dir / "new" / name, target);
            ++done;
            if (after_replace) after_replace(target);
        }
        check_sources(to);
    } catch (...) {
        while (done) {
            const auto& name = edits[--done];
            std::error_code ec;
            fs::rename(stage.dir / "old" / name, dir_ / name, ec);
            if (ec) stage.keep = true;
        }
        check(!stage.keep, "Rollback failed. Recover originals from " + stage.dir.string());
        throw;
    }
}

void SyncSchPcbWorkflow::apply(const SyncChecks& checks, const AfterReplace& after_replace) {
    check(!applied_ && before_ != after_, "No pending sync changes.");
    check_sources(before_);
    PrivateCopy copy;
    copy.populate(after_);
    verify(copy.dir, root_, pcb_, checks);
    for (const auto& [name, bytes] : after_) {
        check(read_file(copy.dir / name) == bytes, "Verification modified " + name);
    }
    replace(before_, after_, after_replace);
    applied_ = true;
}

void SyncSchPcbWorkflow::undo(const AfterReplace& after_replace) {
    check(applied_, "No sync to undo.");
    replace(after_, before_, after_replace);
    applied_ = false;
}

}  // namespace kr
