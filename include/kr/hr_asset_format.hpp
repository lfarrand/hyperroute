// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/footprint_gen.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/schematic_editor.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr::hr_asset {

enum class Kind { unknown, schematic, symbol, footprint, library, project };
Kind detect_hr_asset_kind(const std::filesystem::path& path, std::string_view prefix = {});
std::string_view extension(Kind kind);

struct HrAssetLimits {
    std::size_t max_file_bytes = 256u << 20;
    std::size_t max_sections = 65536;
    std::size_t max_section_bytes = 128u << 20;
    std::size_t max_uncompressed_bytes = 256u << 20;
    std::size_t max_strings = 1u << 20;
    std::size_t max_string_bytes = 16u << 20;
    std::size_t max_depth = 256;
    std::size_t max_nodes = 8u << 20;
};

using Properties = std::map<std::string, std::string>;
struct HrDevice {
    std::string symbol_uuid, component_uuid, package_uuid, device_uuid, part_uuid;
    std::string manufacturer, mpn;
    Properties pin_to_pad;
    bool operator==(const HrDevice&) const = default;
};
struct HrProjectManifest {
    Properties settings, netclasses, rules, variants;
    Properties references; // Relative path -> lowercase SHA-256
    std::string project_json;
    bool operator==(const HrProjectManifest&) const = default;
};

// Text members preserve the complete source file, including trivia and unknown fields.
struct SymbolText {
    std::string text;
};
struct FootprintText {
    std::string text;
};
using Member = std::variant<SymbolText, FootprintText, SchematicLibSymbol, FootprintSpec, HrDevice>;
using HrLibrary = std::map<std::string, Member>;
struct SheetText {
    std::string text;
};
using Asset = std::variant<SheetText, SymbolText, FootprintText, SchematicLibSymbol, FootprintSpec,
                           HrLibrary, HrProjectManifest>;

struct HrAssetInfo {
    Kind kind = Kind::unknown;
    unsigned major = 0, minor = 0;
    std::size_t file_bytes = 0, uncompressed_bytes = 0, source_bytes = 0;
    std::size_t symbols = 0, footprints = 0, devices = 0;
    std::string sha256; // Footer claim until verified
};

Asset import_text(Kind kind, std::string text);
std::string_view export_text(const Asset& asset);
std::string encode_hr_asset(const Asset& asset, bool compress = true, HrAssetLimits limits = {});
Asset decode_hr_asset(std::string_view bytes, HrAssetLimits limits = {});
Asset read_hr_asset_file(const std::filesystem::path& path, HrAssetLimits limits = {});
void write_hr_asset_file(const std::filesystem::path& path, const Asset& asset, bool compress = true,
                         HrAssetLimits limits = {});
void verify_hr_asset_bytes(std::string_view bytes, HrAssetLimits limits = {});
HrAssetInfo inspect_hr_asset_bytes(std::string_view bytes, HrAssetLimits limits = {});
HrAssetInfo inspect_hr_asset_file(const std::filesystem::path& path, HrAssetLimits limits = {});

std::vector<std::string> list_hr_library_members(std::string_view bytes, HrAssetLimits limits = {});
std::optional<Member> find_hr_library_symbol(std::string_view bytes, std::string_view name,
                                             HrAssetLimits limits = {});
std::optional<Member> find_hr_library_footprint(std::string_view bytes, std::string_view name,
                                                HrAssetLimits limits = {});
std::optional<HrDevice> find_hr_library_device(std::string_view bytes, std::string_view name,
                                               HrAssetLimits limits = {});

// Only callers using these adapters need to link the editor and drawing code.
inline SchematicEditor load_hr_schematic(const std::filesystem::path& path,
                                         SchematicEditor::Files children = {}) {
    auto name = path.filename().replace_extension(".kicad_sch").string();
    children[name] = std::get<SheetText>(read_hr_asset_file(path)).text;
    return SchematicEditor(name, std::move(children));
}
inline schematic::Sheet resolve_hr_schematic(const std::filesystem::path& path,
                                             const std::string& project) {
    auto a = read_hr_asset_file(path);
    return schematic::resolve_sheet(parse_kicad_sexpr(std::get<SheetText>(a).text), project);
}
std::string read_bytes(const std::filesystem::path& path, HrAssetLimits limits = {});
void write_atomic(const std::filesystem::path& path, std::string_view bytes);

} // namespace kr::hr_asset
