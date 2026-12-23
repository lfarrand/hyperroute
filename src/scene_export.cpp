// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "scene_export.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

#include "kr/place_route_loop.hpp"
#include "kr/checkpoint.hpp"
#include "kr/cli.hpp"
#include "kr/live_view.hpp"
#include "strict_json.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr::detail {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
constexpr std::size_t mib = 1024 * 1024;
constexpr std::size_t max_board = 128 * mib;
constexpr std::size_t max_scene = 256 * mib;
constexpr std::size_t max_header = 48 * mib;

// Never pass a project path, a STEP file name or arbitrary JSON strings to
// the browser. Restrict displayed names to board references and mask colors.
bool display_name(const std::string& value) {
    return !value.empty() && value.size() <= 128 && value.find_first_of("\\/\":") == std::string::npos &&
           std::none_of(value.begin(), value.end(), [](unsigned char ch) { return ch < 32; });
}

std::string model_file(std::string name, const fs::path& project) {
    std::replace(name.begin(), name.end(), '\\', '/');
    const auto slash = name.find('/');
    const std::string var = name.substr(0, slash);
    if (slash != std::string::npos && (var == "${KISYS3DMOD}" ||
        (var.starts_with("${KICAD") && var.ends_with("_3DMODEL_DIR}")))) {
        name.replace(0, slash, "${KICAD10_3DMODEL_DIR}");
        if (name.ends_with(".wrl") || name.ends_with(".WRL")) name.replace(name.size() - 4, 4, ".step");
    } else if (name.starts_with("${KIPRJMOD}/")) {
        name = project.generic_string() + name.substr(var.size());
    } else if (name.find('$') == std::string::npos && fs::path(name).is_relative()) {
        name = (project / name).generic_string();
    }
    return name;
}

std::string read_limited(const fs::path& path, std::size_t limit) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (size < 0) throw std::runtime_error("Cannot read the file.");
    if (static_cast<std::uintmax_t>(size) > limit) throw std::runtime_error("File exceeds the size limit.");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!in.seekg(0).read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Incomplete file.");
    return bytes;
}

struct Scratch {
    fs::path dir;
    Scratch() {
        std::random_device random;
        dir = fs::temp_directory_path() / ("hyperroute-scene-" + std::to_string(random()) + "-" + std::to_string(random()));
#ifdef _WIN32
        if (!fs::create_directory(dir))
#else
        if (::mkdir(dir.c_str(), 0700) != 0)
#endif
            throw std::runtime_error("Cannot create the temporary folder.");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// Launch with an argument vector. Never put a board path in a shell command.
int export_glb(const fs::path& dir, const std::string& command, const std::function<bool()>& cancel) {
    const auto deadline = std::chrono::steady_clock::now() + 5min;
    const auto output = dir / "board.glb";
    const auto log = dir / "export.log";
    std::vector<std::string> args{command, "pcb", "export", "glb", "--no-dnp", "--subst-models",
        "--cut-vias-in-body", "--include-tracks", "--include-pads", "--include-zones", "--include-silkscreen",
        "--include-soldermask", "-o", output.string(), (dir / "board.kicad_pcb").string()};
    const char* missing = "Cannot start kicad-cli. Check the KiCad installation and PATH.";
    const auto abort = [&] {
        std::error_code ec;
        return cancel() || std::chrono::steady_clock::now() >= deadline || (fs::file_size(output, ec) > max_scene && !ec);
    };
#ifdef _WIN32
    std::wstring line;
    for (const auto& arg : args) {
        if (!line.empty()) line += L' ';
        line += L'"';
        line += fs::path(arg).wstring();
        line += L'"';
    }
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE file = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_NEW, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create the KiCad log.");
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = start.hStdError = file;
    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        dir.c_str(), &start, &process);
    CloseHandle(file);
    if (!started) throw std::runtime_error(missing);
    CloseHandle(process.hThread);
    while (WaitForSingleObject(process.hProcess, 50) == WAIT_TIMEOUT && !abort()) {}
    DWORD code = 0;
    if (GetExitCodeProcess(process.hProcess, &code) && code != STILL_ACTIVE) {
        CloseHandle(process.hProcess);
        return static_cast<int>(code);
    }
    TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, INFINITE);
    CloseHandle(process.hProcess);
#else
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t io;
    if (posix_spawn_file_actions_init(&io) != 0) throw std::runtime_error(missing);
    pid_t pid{};
    const bool started = posix_spawn_file_actions_addopen(&io, STDOUT_FILENO, log.c_str(),
                                                          O_CREAT | O_EXCL | O_WRONLY, 0600) == 0 &&
                         posix_spawn_file_actions_adddup2(&io, STDOUT_FILENO, STDERR_FILENO) == 0 &&
                         posix_spawnp(&pid, argv[0], &io, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&io);
    if (!started) throw std::runtime_error(missing);
    int status = 0;
    for (;;) {
        const auto result = waitpid(pid, &status, WNOHANG);
        if (result == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (result < 0 && errno != EINTR) throw std::runtime_error("Cannot wait for KiCad.");
        if (abort()) break;
        std::this_thread::sleep_for(50ms);
    }
    ::kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
#endif
    throw std::runtime_error("KiCad export stopped. Check the time and size limits.");
}

void open_browser(std::string url, std::ostream& log) {
    if (std::getenv("KR_LIVE_NO_OPEN")) return;
#ifdef _WIN32
    if (reinterpret_cast<std::intptr_t>(ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32)
        return;
#else
#ifdef __APPLE__
    char opener[] = "open";
#else
    char opener[] = "xdg-open";
#endif
    char* args[] = {opener, url.data(), nullptr};
    pid_t pid{};
    if (posix_spawnp(&pid, opener, nullptr, nullptr, args, environ) == 0) {
        // Some launchers wait for the browser to close. Never wait here.
        std::thread([pid] {
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }).detach();
        return;
    }
#endif
    log << "Open the viewer URL in a browser.\n";
}

void require(bool valid) {
    if (!valid) throw std::runtime_error("Invalid KiCad GLB data.");
}

std::size_t word(std::string_view bytes, std::size_t pos) {
    require(pos <= bytes.size() && bytes.size() - pos >= 4);
    std::size_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::size_t(static_cast<unsigned char>(bytes[pos + i])) << (8 * i);
    return value;
}

void put_word(std::string& bytes, std::size_t pos, std::size_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes[pos + i] = static_cast<char>((value >> (8 * i)) & 255);
}

// Emit only the numeric mesh data that the scene loader consumes. Do not
// forward a URI, a name in a material or any exporter-specific metadata.
void emit(std::string& out, const JsonValue& value) {
    using Kind = JsonValue::Kind;
    static const std::set<std::string> fields{"nodes", "meshes", "mesh", "materials", "material", "primitives",
        "translation", "rotation", "children", "attributes", "POSITION", "NORMAL", "indices", "bufferViews",
        "bufferView", "buffers", "buffer", "byteLength", "byteOffset", "byteStride", "accessors", "componentType",
        "count", "type", "pbrMetallicRoughness", "baseColorFactor", "scene", "scenes", "name"};
    if (value.kind == Kind::Number) {
        char buf[64];
        const auto result = std::to_chars(buf, buf + sizeof(buf), value.num_val);
        require(result.ec == std::errc{});
        out.append(buf, result.ptr);
    } else if (value.kind == Kind::Array) {
        out += '[';
        for (const auto& element : value.arr_val) {
            if (out.back() != '[') out += ',';
            emit(out, element);
        }
        out += ']';
    } else if (value.kind == Kind::Object) {
        out += '{';
        for (const auto& [key, member] : value.obj_val) {
            if (!fields.contains(key)) continue;
            if (out.back() != '{') out += ',';
            out += '"';
            out += key;
            out += "\":";
            emit(out, member);
        }
        out += '}';
    } else {
        require(value.kind == Kind::String && display_name(value.str_val));
        out += '"';
        out += value.str_val;
        out += '"';
    }
}

std::string report_missing(const std::set<std::string>& missing) {
    std::string text;
    for (const auto& ref : missing) {
        if (!text.empty()) text += ", ";
        text += ref;
    }
    return text.empty() ? "" : " No model for " + text + ".";
}

}  // namespace

SceneSource prepare_scene(const std::string& board, const fs::path& project) {
    if (board.size() > max_board) throw std::runtime_error("Board exceeds the size limit.");
    const auto root = parse_kicad_sexpr(board);
    if (root.head() != "kicad_pcb") throw std::runtime_error("Expected a KiCad board.");
    SceneSource result;
    const auto* setup = root.find("setup");
    if (const auto* stack = setup ? setup->find("stackup") : nullptr) {
        for (const auto* layer : stack->find_all("layer")) {
            const auto* color = layer->find("color");
            if (color && layer->atom_at(1) == "F.Mask" && display_name(color->atom_at(1)))
                result.mask = color->atom_at(1);
        }
    }
    std::size_t offset = 0;
    for (const auto* part : root.find_all("footprint")) {
        if (const auto* dnp = part->find("dnp"); dnp && dnp->atom_at(1) == "yes") continue;
        for (const auto* field : part->find_all("property")) {
            if (field->atom_at(1) == "Reference" && display_name(field->atom_at(2))) {
                result.references.insert(field->atom_at(2));
                if (!part->find("model")) result.without_model.insert(field->atom_at(2));
            }
        }
        for (const auto* model : part->find_all("model")) {
            const auto& name = model->atom_at(1);
            if (name.empty()) continue;
            const auto updated = model_file(name, project);
            if (updated == name) continue;
            const auto& token = model->items[1];
            result.board.append(board, offset, token.byte_start - offset);
            result.board += quote_kicad_string(updated);
            offset = token.byte_end;
        }
    }
    result.board.append(board, offset);
    return result;
}

std::string filter_scene(std::string glb, const SceneSource& source, int exit_code, std::ostream& log) {
    require(glb.size() <= max_scene && glb.starts_with("glTF") && word(glb, 4) == 2 && word(glb, 8) == glb.size());
    const auto length = word(glb, 12);
    require(length <= max_header && length % 4 == 0 && length + 28 <= glb.size() && glb.compare(16, 4, "JSON") == 0);
    require(word(glb, 20 + length) == glb.size() - length - 28 && glb.compare(24 + length, 4, "BIN\0", 4) == 0);
    JsonValue doc;
    std::string error;
    require(StrictJsonParser(std::string_view(glb).substr(20, length)).parse(doc, error));
    auto& root = doc.obj_val;
    root.erase("name");
    for (const auto* key : {"nodes", "meshes", "accessors", "bufferViews", "materials", "scenes", "buffers"})
        require(!root[key].arr_val.empty());
    auto missing = source.references;
    for (auto& node : root["nodes"].arr_val) {
        auto& obj = node.obj_val;
        const auto& name = obj["name"].str_val;
        if (source.references.contains(name) && obj.contains("children") && !obj.at("children").arr_val.empty())
            missing.erase(name);
        else
            obj.erase("name");
    }
    static const std::set<std::string> layers{"PCB", "copper", "via", "pad", "soldermask", "silkscreen"};
    bool body = false;
    for (auto& mesh : root["meshes"].arr_val) {
        auto& name = mesh.obj_val["name"];
        const auto suffix = name.str_val.substr(name.str_val.rfind('_') + 1);
        name.kind = JsonValue::Kind::String;
        name.str_val = layers.contains(suffix) ? suffix : "part";
        body |= suffix == "PCB";
        require(!mesh.obj_val["primitives"].arr_val.empty());
    }
    require(body);
    for (const auto* key : {"accessors", "bufferViews", "materials", "scenes", "buffers"})
        for (auto& element : root[key].arr_val) element.obj_val.erase("name");
    std::string header;
    emit(header, doc);
    header.pop_back();
    header += R"(,"asset":{"version":"2.0"},"extras":{"mask":")";
    header += source.mask;
    if (!source.diagnostic.empty()) header += R"(","message":")" + source.diagnostic;
    header += R"(","exitCode":)" + std::to_string(exit_code) + R"(,"missing":[)";
    for (const auto& ref : missing) {
        if (header.back() != '[') header += ',';
        header += '"';
        header += ref;
        header += '"';
    }
    header += "]}}";
    while (header.size() % 4 != 0) header += ' ';
    require(header.size() <= max_header && glb.size() - length + header.size() <= max_scene);
    glb.replace(20, length, header);
    put_word(glb, 8, glb.size());
    put_word(glb, 12, header.size());
    if (!missing.empty()) log << "3D scene:" << report_missing(missing) << '\n';
    return glb;
}

void hold_viewer(LiveViewServer& server, const std::string& board, const fs::path& project, std::ostream& log,
                 const std::function<bool()>& cancel, const std::string& command) {
    const auto stopped = [&] { return server.stop_requested() || cancel(); };
    if (stopped()) return;
    int code = 0;
    SceneSource source;
    try {
        if (!board.empty()) {
            source = prepare_scene(board, project);
            Scratch scratch;
            std::ofstream out(scratch.dir / "board.kicad_pcb", std::ios::binary);
            out << source.board;
            out.close();
            if (!out) throw std::runtime_error("Cannot write the temporary board.");
            code = export_glb(scratch.dir, command, stopped);
            if (code != 0) {
                log << "kicad-cli returned " << code << ".\n";
                std::ifstream diagnostics(scratch.dir / "export.log", std::ios::binary);
                char line[4096];
                // Only known messages can go on the page. KiCad includes local paths.
                source.diagnostic = "KiCad reported an export error.";
                for (int n = 0; n < 32 && diagnostics.getline(line, sizeof(line)); ++n) {
                    log << line << '\n';
                    const std::string_view text(line);
                    if (text.starts_with("readVRML() failed"))
                        source.diagnostic = "KiCad could not read a VRML model.";
                    else if (text.starts_with("No model for filename") && source.diagnostic.starts_with("KiCad reported"))
                        source.diagnostic = "KiCad could not find a model.";
                }
            }
            // KiCad can write a usable GLB and report a model error at the same time.
            auto glb = read_limited(scratch.dir / "board.glb", max_scene);
            server.publish_scene(filter_scene(std::move(glb), source, code, log));
        } else {
            server.scene_error("The 3D scene needs --pcb-in and --pcb-out. The live views are available.");
        }
    } catch (const std::exception& e) {
        log << "3D scene: " << e.what() << '\n';
        // Filesystem and parser exceptions can contain private paths.
        std::string message = "Cannot load the KiCad scene. Check the terminal for details.";
        if (code != 0) {
            message = "kicad-cli returned " + std::to_string(code) + ". " + source.diagnostic +
                      " No usable scene. Cannot check the model files." + report_missing(source.without_model);
            log << message << '\n';
        } else if (std::string_view(e.what()).starts_with("Cannot start kicad-cli")) message = e.what();
        server.scene_error(message);
    }
    log.flush();
    while (!stopped()) std::this_thread::sleep_for(50ms);
}

int view_board(const fs::path& path, int port, std::ostream& log) {
    try {
        ScopedSignalStop guard;
        auto text = read_limited(path, max_board);
        auto pcb = read_kicad_pcb(text);
        auto board = build_verifier_board_from_kicad_pcb(pcb, extract_placement_board(pcb), nullptr);
        board.name = "Board";
        LiveSnapshot snapshot;
        snapshot.phase = "Board";
        snapshot.done = true;
        const auto index = [](const auto& items, const std::string& name) {
            const auto it = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.name == name; });
            return it == items.end() ? -1 : static_cast<int>(it - items.begin());
        };
        const auto add = [&](const KiCadSegment& track) {
            snapshot.segments.push_back({index(board.nets, track.net_name), index(board.layers, track.layer),
                track.width_um, track.start_um.x, -track.start_um.y, track.end_um.x, -track.end_um.y});
        };
        for (const auto& line : pcb.segments) add(line);
        for (const auto& arc : pcb.arcs)
            for (const auto& line : arc.chords()) add(line);
        for (const auto& via : pcb.vias) {
            snapshot.vias_list.push_back({index(board.nets, via.net_name), via.position_um.x, -via.position_um.y,
                via.size_um, index(board.layers, via.start_layer), index(board.layers, via.end_layer)});
        }
        snapshot.vias = static_cast<int>(snapshot.vias_list.size());
        LiveViewServer server;
        std::string error;
        if (!server.start(board, port, &error)) throw std::runtime_error(error);
        server.prepare_scene();
        server.publish(snapshot);
        log << "Live viewer: " << server.url() << std::endl;
        open_browser(server.url(), log);
        hold_viewer(server, text, fs::absolute(path).parent_path(), log, stop_requested);
        return kExitOk;
    } catch (const std::exception& e) {
        log << "error: --live-board: " << e.what() << '\n';
        return kExitError;
    }
}

}  // namespace kr::detail
