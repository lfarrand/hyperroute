// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/hr_asset_format.hpp"
#include "kr/input_sha256.hpp"

#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace kr::hr_asset;
using View = std::string_view;
void require(bool ok, const char* reason) {
    if (!ok)
        throw std::invalid_argument(reason);
}
Kind source(const fs::path& file) {
    auto ext = file.extension();
    if (ext == ".kicad_sch")
        return Kind::schematic;
    if (ext == ".kicad_sym")
        return Kind::symbol;
    if (ext == ".kicad_mod")
        return Kind::footprint;
    if (ext == ".kicad_pro")
        return Kind::project;
    return Kind::unknown;
}
std::string utf8(const fs::path& path) {
    auto s = path.generic_u8string();
    return {s.begin(), s.end()};
}
fs::path as_path(View s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}
void convert(const fs::path& input, const fs::path& output) {
    auto kind = source(input);
    if (kind != Kind::unknown) {
        require(detect_hr_asset_kind(output) == kind, "wrong native output extension");
        write_hr_asset_file(output, import_text(kind, read_bytes(input)));
    } else {
        kind = source(output);
        require(kind != Kind::unknown && detect_hr_asset_kind(input) == kind, "unsupported conversion");
        auto a = read_hr_asset_file(input);
        write_atomic(output, export_text(a));
    }
}
void pack_library(const fs::path& output, const std::vector<fs::path>& args) {
    require(output.extension() == ".hr_lib", "expected .hr_lib output");
    HrLibrary lib;
    for (std::size_t i = 3; i < args.size(); ++i) {
        auto& path = args[i];
        auto kind = source(path);
        auto a = kind == Kind::unknown ? read_hr_asset_file(path) : import_text(kind, read_bytes(path));
        auto name = utf8(path.filename());
        std::visit(
            [&](auto& m) {
                if constexpr (std::is_constructible_v<Member, decltype(m)>)
                    require(lib.emplace(name, std::move(m)).second, "duplicate member name");
                else
                    throw std::invalid_argument("expected symbol or footprint input");
            },
            a);
    }
    write_hr_asset_file(output, lib);
}
void extract_library(const fs::path& input, const fs::path& folder) {
    auto asset = read_hr_asset_file(input);
    auto& library = std::get<HrLibrary>(asset);
    fs::create_directories(folder);
    for (auto& [name, m] : library) {
        require(name != "." && name != ".." && name.find_first_of("/\\:") == View::npos,
                "unsafe member name");
        auto file = as_path(name);
        fs::path path = folder / file;
        auto save = [&](const auto& item, Kind kind) {
            if (source(file) == kind) {
                require(!fs::exists(path), "destination exists");
                write_atomic(path, item.text);
            } else {
                if (detect_hr_asset_kind(file) != kind)
                    path += extension(kind);
                require(!fs::exists(path), "destination exists");
                write_hr_asset_file(path, item);
            }
        };
        if (auto s = std::get_if<SymbolText>(&m))
            save(*s, Kind::symbol);
        else if (auto f = std::get_if<FootprintText>(&m))
            save(*f, Kind::footprint);
        else {
            auto kind = m.index() == 2 ? Kind::symbol : m.index() == 3 ? Kind::footprint : Kind::library;
            if (detect_hr_asset_kind(file) != kind)
                path += extension(kind);
            require(!fs::exists(path), "destination exists");
            if (kind == Kind::symbol)
                write_hr_asset_file(path, std::get<kr::SchematicLibSymbol>(m));
            else if (kind == Kind::footprint)
                write_hr_asset_file(path, std::get<kr::FootprintSpec>(m));
            else
                write_hr_asset_file(path, HrLibrary{{name, m}});
        }
    }
}
void pack_project(const fs::path& output, const std::vector<fs::path>& args) {
    require(output.extension() == ".hr_pro" && args.size() % 2 == 1,
            "expected .hr_pro output and option/value pairs");
    HrProjectManifest project;
    bool board = false, sheet = false;
    for (std::size_t i = 3; i < args.size(); i += 2) {
        auto& option = args[i];
        auto& path = args[i + 1];
        auto kind = detect_hr_asset_kind(path);
        if (option == "--kicad-pro") {
            require(source(path) == Kind::project && project.project_json.empty(),
                    "expected one project JSON");
            project.project_json = read_bytes(path);
            require(!project.project_json.empty(), "empty project JSON");
            continue;
        }
        if (option == "--board") {
            require(!board && path.extension() == ".hr", "expected one .hr board");
            board = true;
        } else if (option == "--schematic") {
            require(!sheet && kind == Kind::schematic, "expected one .hr_sch sheet");
            sheet = true;
        } else
            require(option == "--lib" &&
                        (kind == Kind::library || kind == Kind::symbol || kind == Kind::footprint),
                    "expected --lib and a native library, symbol or footprint");
        auto bytes = read_bytes(path);
        if (kind != Kind::unknown) {
            detect_hr_asset_kind(path, bytes);
            verify_hr_asset_bytes(bytes);
        }
        auto relative = fs::absolute(path).lexically_normal().lexically_relative(
            fs::absolute(output).parent_path().lexically_normal());
        require(project.references.emplace(utf8(relative), kr::input_sha256(bytes)).second,
                "duplicate project path");
    }
    require(board && sheet, "project requires --board and --schematic");
    write_hr_asset_file(output, project);
}
int run(const std::vector<fs::path>& args) {
    require(args.size() >= 3,
            "usage: hyperroute-asset convert|pack-lib|extract-lib|pack-project|inspect|verify FILE ...");
    auto& command = args[1];
    auto& file = args[2];
    if (command == "convert" && args.size() == 4)
        convert(file, args[3]);
    else if (command == "pack-lib" && args.size() >= 4)
        pack_library(file, args);
    else if (command == "extract-lib" && args.size() == 4)
        extract_library(file, args[3]);
    else if (command == "pack-project")
        pack_project(file, args);
    else if (command == "verify" && args.size() == 3) {
        (void)read_hr_asset_file(file);
        std::cout << "verified\n";
    } else if (command == "inspect" && args.size() == 3) {
        auto info = inspect_hr_asset_file(file);
        auto basis = info.source_bytes ? info.source_bytes : info.uncompressed_bytes;
        std::cout << "{\"kind\":\"" << extension(info.kind) << "\",\"version\":\"" << info.major << '.'
                  << info.minor << "\",\"file_bytes\":" << info.file_bytes
                  << ",\"uncompressed_bytes\":" << info.uncompressed_bytes
                  << ",\"source_bytes\":" << info.source_bytes << ",\"compression_ratio\":"
                  << static_cast<double>(info.file_bytes) / static_cast<double>(basis)
                  << ",\"symbols\":" << info.symbols << ",\"footprints\":" << info.footprints
                  << ",\"devices\":" << info.devices << ",\"sha256\":\"" << info.sha256
                  << "\",\"verified\":false}\n";
    } else
        throw std::invalid_argument("unknown command or argument count");
    return 0;
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
    try {
    return run(std::vector<std::filesystem::path>(argv, argv + argc));
} catch (const std::exception& e) {
    std::cerr << "hyperroute-asset: " << e.what() << '\n';
    return 1;
}
