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
#include "name_hint.hpp"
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

// KiCad text is UTF-8. Keep native Windows paths wide until we write the copy.
std::string portable_path(const fs::path& path) {
    const auto bytes = path.u8string();
    std::string result(bytes.begin(), bytes.end());
    std::replace(result.begin(), result.end(), '\\', '/');
    return result;
}

fs::path environment_path(const std::string& name) {
#ifdef _WIN32
    const auto* value = _wgetenv(fs::path(name).c_str());
#else
    const auto* value = std::getenv(name.c_str());
#endif
    return value ? fs::path(value) : fs::path{};
}

bool library_variable(std::string_view name) {
    if (name == "KISYS3DMOD") return true;
    if (!name.starts_with("KICAD") || !name.ends_with("_3DMODEL_DIR")) return false;
    name.remove_prefix(5);
    name.remove_suffix(std::string_view("_3DMODEL_DIR").size());
    return !name.empty() && name.find_first_not_of("0123456789") == std::string_view::npos;
}

// Reject UNC paths, device paths, URLs and further variable substitutions.
// A drive letter is only valid in an absolute path.
bool local_path(std::string_view path) {
    if (path.empty() || static_cast<unsigned char>(path.front()) <= ' ' || path.starts_with("//") ||
        path.starts_with("/??") || path.find_first_of("$%\r\n\t") != std::string_view::npos ||
        path.find('\0') != std::string_view::npos)
        return false;
    const bool drive = path.size() >= 3 && path.substr(1, 2) == ":/" &&
                       ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z'));
    return path.find(':', drive ? 2 : 0) == std::string_view::npos && !(drive && path.substr(2).starts_with("//"));
}

std::string model_file(std::string name, const fs::path& project) {
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.starts_with("kicad-embed://")) {
        const auto embedded = std::string_view(name).substr(14);
        return local_path(embedded) && embedded.front() != '/' ? name : "";
    }
    std::string variable;
    if (name.starts_with("${") || name.starts_with("$(")) {
        const auto end = name.find(name[1] == '{' ? "}/" : ")/", 2);
        if (end == std::string::npos) return {};
        variable = name.substr(2, end - 2);
        name.erase(0, end + 2);
    } else if (name.starts_with(':')) {
        const auto end = name.find(':', 1);
        if (end == std::string::npos) return {};
        variable = name.substr(1, end - 1);
        name.erase(0, end + 1);
    }
    if (!local_path(name)) return {};
    const fs::path relative(std::u8string(name.begin(), name.end()));
    if (!variable.empty()) {
        if (name.front() == '/' || name.find(':') != std::string::npos) return {};
        if (library_variable(variable)) {
            // The installed library is the only variable left for KiCad.
            const auto library = portable_path(environment_path("KICAD10_3DMODEL_DIR"));
            if (!library.empty() && !local_path(library)) return {};
            if (name.ends_with(".wrl") || name.ends_with(".WRL")) name.replace(name.size() - 4, 4, ".step");
            return "${KICAD10_3DMODEL_DIR}/" + name;
        }
        if (variable != "KIPRJMOD") {
            if (variable.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_")
                != std::string::npos) return {};
            const auto dir = environment_path(variable);
            const auto root = portable_path(dir);
            if (!local_path(root) || !dir.is_absolute()) return {};
            return portable_path(dir / relative);
        }
    }
    if (relative.is_absolute()) return name;
    // Only the user can supply the share root. Do not let the board leave it.
    const auto base = portable_path(project);
    if (base.starts_with("//")) {
        if (relative.has_root_path() || std::find(relative.begin(), relative.end(), "..") != relative.end())
            return {};
        return "${KR_SCENE_PROJECT}/" + name;
    }
    return portable_path(project / relative);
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
    std::ostream& log;
    explicit Scratch(std::ostream& diagnostics) : log(diagnostics) {
        std::random_device random;
        dir = fs::temp_directory_path() / ("hyperroute-scene-" + std::to_string(random()) + "-" + std::to_string(random()));
#ifdef _WIN32
        if (!fs::create_directory(dir))
#else
        if (::mkdir(dir.c_str(), 0700) != 0)
#endif
            throw std::runtime_error("Cannot create the temporary folder.");
    }
    ~Scratch() { remove_scene_folder(dir, log); }
};

// Resolve a bare executable ourselves. CreateProcess searches the current
// directory before PATH, even if the caller supplied a different working folder.
fs::path executable(const fs::path& command) {
    if (command.is_absolute()) return command;
    if (command.has_parent_path()) return {};
    auto file = command;
#ifdef _WIN32
    if (!file.has_extension()) file += L".exe";
    constexpr auto separator = L';';
#else
    constexpr auto separator = ':';
#endif
    const auto path = environment_path("PATH").native();
    std::size_t start = 0;
    for (;;) {
        const auto end = path.find(separator, start);
        auto entry = path.substr(start, end - start);
        if (entry.size() >= 2 && entry.front() == '"' && entry.back() == '"') entry = entry.substr(1, entry.size() - 2);
        const fs::path folder(entry);
        if (folder.is_absolute()) {
            const auto candidate = folder / file;
            std::error_code ec;
            if (fs::is_regular_file(candidate, ec)) {
#ifdef _WIN32
                return candidate;
#else
                if (::access(candidate.c_str(), X_OK) == 0) return candidate;
#endif
            }
        }
        if (end == fs::path::string_type::npos) return {};
        start = end + 1;
    }
}

#ifdef _WIN32
struct WinHandle {
    HANDLE value = nullptr;
    WinHandle() = default;
    explicit WinHandle(HANDLE handle) : value(handle) {}
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
    ~WinHandle() { reset(); }
    bool valid() const { return value != nullptr && value != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return value; }
    HANDLE release() {
        HANDLE handle = value;
        value = nullptr;
        return handle;
    }
    void reset(HANDLE handle = nullptr) {
        if (valid()) CloseHandle(value);
        value = handle;
    }
};
#else
struct ViewerHangup {
    struct sigaction previous {};
    bool installed = false;
    ViewerHangup() {
        struct sigaction action {};
        action.sa_handler = [](int) { request_stop(); };
        sigemptyset(&action.sa_mask);
        installed = sigaction(SIGHUP, &action, &previous) == 0;
    }
    ~ViewerHangup() {
        if (installed) sigaction(SIGHUP, &previous, nullptr);
    }
};
#endif

// Launch with an argument vector. Never put a board path in a shell command.
int export_glb(const fs::path& dir, const fs::path& project, const std::string& command,
               const std::function<bool()>& cancel) {
    const auto deadline = std::chrono::steady_clock::now() + 5min;
    const auto output = dir / "board.glb";
    const auto log = dir / "export.log";
    const auto program = executable(command);
    std::vector<fs::path> args{program, "pcb", "export", "glb", "--no-dnp", "--subst-models",
        "--cut-vias-in-body", "--include-tracks", "--include-pads", "--include-zones", "--include-inner-copper",
        "--include-silkscreen", "--include-soldermask"};
    // Only the caller can name the project share. Keep it out of the board.
    if (portable_path(project).starts_with("//")) {
        args.emplace_back("--define-var");
        args.emplace_back(fs::path("KR_SCENE_PROJECT=").native() + project.native());
    }
    args.insert(args.end(), {"-o", output, dir / "board.kicad_pcb"});
    const char* missing = "Cannot start kicad-cli. Check the KiCad installation and PATH.";
    if (program.empty()) throw std::runtime_error(missing);
    const auto abort = [&] {
        std::error_code ec;
        if (cancel() || std::chrono::steady_clock::now() >= deadline) return true;
        if (fs::file_size(output, ec) > max_scene && !ec) return true;
        return fs::file_size(log, ec) > 4 * mib && !ec;
    };
#ifdef _WIN32
    std::wstring line;
    for (const auto& arg : args) {
        if (!line.empty()) line += L' ';
        line += L'"';
        // A Windows file name cannot contain a quote. Double any trailing
        // backslashes, so the final one cannot escape the closing quote.
        const auto& text = arg.native();
        line += text;
        for (auto it = text.rbegin(); it != text.rend() && *it == L'\\'; ++it) line += L'\\';
        line += L'"';
    }
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    WinHandle file(CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_NEW, 0, nullptr));
    if (!file.valid()) throw std::runtime_error("Cannot create the KiCad log.");
    WinHandle nul(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0,
                              nullptr));
    if (!nul.valid()) throw std::runtime_error(missing);

    SIZE_T attr_bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_bytes);
    if (attr_bytes == 0) throw std::runtime_error(missing);
    std::vector<unsigned char> attr_storage(attr_bytes);
    auto* attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_storage.data());
    if (!InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_bytes)) throw std::runtime_error(missing);
    struct AttrListGuard {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~AttrListGuard() { DeleteProcThreadAttributeList(list); }
    } attr_guard{attr_list};
    HANDLE inherited[] = {nul.get(), file.get()};
    if (!UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited),
                                   nullptr, nullptr))
        throw std::runtime_error(missing);

    WinHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job.valid()) throw std::runtime_error(missing);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw std::runtime_error(missing);

    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = nul.get();
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = file.get();
    start.lpAttributeList = attr_list;
    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                        dir.c_str(), &start.StartupInfo, &process);
    file.reset();
    nul.reset();
    if (!started) throw std::runtime_error(missing);

    struct ExportJob {
        WinHandle job;
        WinHandle process;
        void teardown() {
            if (job.valid()) {
                TerminateJobObject(job.get(), 1);
                if (process.valid()) WaitForSingleObject(process.get(), INFINITE);
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
                const auto drain = std::chrono::steady_clock::now() + 5s;
                while (QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation, &accounting,
                                                 sizeof(accounting), nullptr) &&
                       accounting.ActiveProcesses != 0 && std::chrono::steady_clock::now() < drain) {
                    Sleep(10);
                }
                job.reset();
            } else if (process.valid()) {
                TerminateProcess(process.get(), 1);
                WaitForSingleObject(process.get(), INFINITE);
            }
            process.reset();
        }
        ~ExportJob() { teardown(); }
    } active;
    active.process.reset(process.hProcess);
    WinHandle thread(process.hThread);
    if (!AssignProcessToJobObject(job.get(), active.process.get())) throw std::runtime_error(missing);
    active.job.reset(job.release());
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) throw std::runtime_error(missing);
    thread.reset();

    while (WaitForSingleObject(active.process.get(), 50) == WAIT_TIMEOUT && !abort()) {}
    DWORD code = 0;
    const bool exited = GetExitCodeProcess(active.process.get(), &code) && code != STILL_ACTIVE;
    // Terminate the entire job (wrapper and every descendant) and wait until all
    // processes exit and release temp-file handles before Scratch removes dir.
    // Unrelated processes outside this job are untouched.
    active.teardown();
    if (exited) return static_cast<int>(code);
#else
    std::vector<char*> argv;
    for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t io;
    if (posix_spawn_file_actions_init(&io) != 0) throw std::runtime_error(missing);
    struct ActionsGuard {
        posix_spawn_file_actions_t& actions;
        ~ActionsGuard() { posix_spawn_file_actions_destroy(&actions); }
    } io_guard{io};
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr) != 0) throw std::runtime_error(missing);
    struct AttrGuard {
        posix_spawnattr_t& attributes;
        ~AttrGuard() { posix_spawnattr_destroy(&attributes); }
    } attr_guard{attr};
    short flags = POSIX_SPAWN_SETPGROUP;
#ifdef __APPLE__
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    pid_t pid{};
    const bool started = posix_spawnattr_setflags(&attr, flags) == 0 &&
                         posix_spawnattr_setpgroup(&attr, 0) == 0 &&
                         posix_spawn_file_actions_addopen(&io, STDIN_FILENO, "/dev/null", O_RDONLY, 0) == 0 &&
                         posix_spawn_file_actions_addopen(&io, STDOUT_FILENO, log.c_str(),
                                                          O_CREAT | O_EXCL | O_WRONLY, 0600) == 0 &&
                         posix_spawn_file_actions_adddup2(&io, STDOUT_FILENO, STDERR_FILENO) == 0 &&
                         posix_spawn(&pid, program.c_str(), &io, &attr, argv.data(), environ) == 0;
    if (!started) throw std::runtime_error(missing);

    struct ExportGroup {
        pid_t pid = 0;
        int terminate(bool graceful) {
            int status = 0;
            if (pid <= 0) return status;
            if (graceful) {
                // Signal the whole export process group (-pid) while keeping the group
                // leader unreaped so the PGID stays pinned until the final SIGKILL.
                ::kill(-pid, SIGTERM);
                const auto grace = std::chrono::steady_clock::now() + 250ms;
                while (std::chrono::steady_clock::now() < grace) {
                    siginfo_t info{};
                    if (::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
                        info.si_pid == pid)
                        break;
                    std::this_thread::sleep_for(10ms);
                }
            }
            ::kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            const pid_t pgid = pid;
            pid = 0;
            // Wait briefly for any SIGKILL'd descendants in the group to finish exiting
            // and close temp-file descriptors before Scratch removes the directory.
            const auto drain = std::chrono::steady_clock::now() + 2s;
            while (std::chrono::steady_clock::now() < drain) {
                if (::kill(-pgid, 0) < 0 && errno == ESRCH) break;
                std::this_thread::sleep_for(10ms);
            }
            return status;
        }
        ~ExportGroup() { terminate(false); }
    } group{pid};

    for (;;) {
        siginfo_t info{};
        const int result = ::waitid(P_PID, static_cast<id_t>(group.pid), &info, WEXITED | WNOHANG | WNOWAIT);
        if (result == 0 && info.si_pid == group.pid) {
            const int status = group.terminate(false);
            return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        }
        if (result < 0 && errno != EINTR) throw std::runtime_error("Cannot wait for KiCad.");
        if (abort()) break;
        std::this_thread::sleep_for(50ms);
    }
    group.terminate(true);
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
        "count", "type", "pbrMetallicRoughness", "baseColorFactor", "metallicFactor", "roughnessFactor", "scene", "scenes", "name"};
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

void remove_scene_folder(const fs::path& dir, std::ostream& log) {
    std::error_code ec;
#ifdef _WIN32
    // A scanner can keep a file open briefly after KiCad exits.
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    do {
        fs::remove_all(dir, ec);
        if (!ec) return;
        std::this_thread::sleep_for(50ms);
    } while (std::chrono::steady_clock::now() < deadline);
#else
    fs::remove_all(dir, ec);
    if (!ec) return;
#endif
    log << "Cannot remove the temporary scene folder " << single_line(portable_path(dir))
        << " (error " << ec.value() << ").\n";
}

namespace {

bool data_bar(const KiCadSExpr& item) {
    return !item.is_list && !item.quoted && item.atom == "|";
}

// Rebuild the copy from tokens. Never send an unparsed span to KiCad.
void write_scene_record(std::string& out, const KiCadSExpr& node, std::size_t& line_start) {
    if (!node.is_list) {
        if (data_bar(node)) throw ParseError("unexpected '|' outside embedded KiCad data", node.line);
        if (node.quoted || node.atom.find_first_of("#\\") != std::string::npos)
            out += quote_kicad_string(node.atom);
        else
            out += node.atom;
    } else if (node.head() == "data" && !node.items.front().quoted && node.size() >= 3 &&
               data_bar(node.items[1]) && data_bar(node.items.back())) {
        // KiCad encloses the base64 text of an embedded file in two bars.
        out += "(data |";
        for (std::size_t i = 2; i + 1 < node.size(); ++i) {
            const auto& chunk = node.items[i];
            if (chunk.is_list || chunk.quoted || chunk.atom.find_first_not_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::string::npos)
                throw ParseError("invalid embedded KiCad data", chunk.line);
            if (i != 2) out += '\n';
            out += chunk.atom;
        }
        out += "|)";
    } else {
        out += '(';
        for (std::size_t i = 0; i < node.size(); ++i) {
            if (i && node.items[i].is_list && out.size() - line_start >= 1024) {
                out += '\n';
                line_start = out.size();
            } else if (i) {
                out += ' ';
            }
            write_scene_record(out, node.items[i], line_start);
        }
        out += ')';
    }
    if (out.size() > max_board) throw std::runtime_error("Export copy exceeds the size limit.");
}

bool footprint(const KiCadSExpr& node) {
    return node.head() == "footprint" || node.head() == "module";
}

void check_scene_models(const KiCadSExpr& node, int depth = 0, bool in_part = false) {
    if (node.head() == "model") {
        const auto& path = node.atom_at(1);
        if (!in_part || !node.items[1].quoted || path.find_first_not_of("/\\") >= 2)
            throw ParseError("unsafe model path in KiCad export", node.line);
    }
    const bool part = depth == 1 && footprint(node);
    for (const auto& item : node.items)
        if (item.is_list) check_scene_models(item, depth + 1, part);
}

SceneSource filtered_scene(KiCadSExpr root, const fs::path& project) {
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
    std::size_t path_bytes_left = max_board;
    for (auto& part : root.items) {
        if (!footprint(part)) continue;
        bool dnp = false;
        if (const auto* attr = part.find("attr")) {
            for (const auto& item : attr->items)
                if (!item.is_list && item.atom == "dnp") dnp = true;
        }
        std::string ref;
        for (const auto* field : part.find_all("property")) {
            const auto& key = field->atom_at(1);
            const auto& value = field->atom_at(2);
            if (key == "Reference" && ref.empty()) ref = value;
            if ((key == "DNP" || key == "dnp") &&
                (value == "yes" || value == "true" || value == "1" || value == "YES" || value == "TRUE"))
                dnp = true;
        }
        for (const auto* field : part.find_all("fp_text"))
            if (field->atom_at(1) == "reference" && ref.empty()) ref = field->atom_at(2);
        // Filter every model, even if the exporter should omit the footprint.
        bool has_model = false;
        for (auto& model : part.items) {
            if (model.head() != "model") continue;
            auto path = model_file(model.atom_at(1), project);
            // Many short names can expand to the same long project path.
            if (path.size() > path_bytes_left) throw std::runtime_error("Export copy exceeds the size limit.");
            path_bytes_left -= path.size();
            model.items[1].atom = std::move(path);
            model.items[1].quoted = true;
            has_model = true;
        }
        const auto refused = std::erase_if(part.items, [](const KiCadSExpr& item) {
            return item.head() == "model" && item.atom_at(1).empty();
        });
        if (dnp) continue;
        if (!display_name(ref) || ref.starts_with("Hidden reference ")) {
            const auto label = "Hidden reference " + std::to_string(result.hidden.size() + 1);
            ref = result.hidden.emplace(ref, label).first->second;
        }
        result.references.insert(ref);
        if (!has_model || refused) result.without_model.insert(ref);
    }
    std::size_t line_start = 0;
    write_scene_record(result.board, root, line_start);
    return result;
}

}  // namespace

SceneSource prepare_scene(const std::string& input, const fs::path& project) {
    if (input.size() > max_board) throw std::runtime_error("Board exceeds the size limit.");
    auto result = filtered_scene(parse_kicad_for_export(input), project);
    // Release the source tree before reading the exact bytes for the exporter.
    check_scene_models(parse_kicad_for_export(result.board));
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
    if (source.package) {
        require(root["asset"].obj_val["generator"].str_val == "HyperRoute package" &&
                root["nodes"].arr_val.size() == 1 && root["meshes"].arr_val.size() == 1 &&
                root["meshes"].arr_val.front().obj_val["primitives"].arr_val.size() == 3 &&
                root["buffers"].arr_val.size() == 1 &&
                root["buffers"].arr_val.front().obj_val["byteLength"].int_val ==
                    static_cast<long long>(glb.size() - length - 28));
    }
    auto missing = source.references;
    for (auto& node : root["nodes"].arr_val) {
        auto& obj = node.obj_val;
        auto& name = obj["name"].str_val;
        if (!name.empty()) {
            if (const auto it = source.hidden.find(name); it != source.hidden.end()) name = it->second;
        }
        if (source.references.contains(name) && obj.contains("children") && !obj.at("children").arr_val.empty()) {
            if (!source.without_model.contains(name)) missing.erase(name);
        } else {
            obj.erase("name");
        }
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
    require(body || source.package);
    for (const auto* key : {"accessors", "bufferViews", "materials", "scenes", "buffers"})
        for (auto& element : root[key].arr_val) element.obj_val.erase("name");
    std::string header;
    emit(header, doc);
    header.pop_back();
    header += R"(,"asset":{"version":"2.0"},"extras":{)";
    if (source.package) header += R"("package":true,)";
    header += R"("mask":")";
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
#ifndef _WIN32
    ViewerHangup hangup;
#endif
    const auto stopped = [&] { return server.stop_requested() || cancel(); };
    if (stopped()) return;
    int code = 0;
    SceneSource source;
    try {
        if (!board.empty()) {
            source = prepare_scene(board, project);
            Scratch scratch(log);
            std::ofstream out(scratch.dir / "board.kicad_pcb", std::ios::binary);
            out << source.board;
            out.close();
            if (!out) throw std::runtime_error("Cannot write the temporary board.");
            code = export_glb(scratch.dir, project, command, stopped);
            if (code != 0) {
                log << "kicad-cli returned " << code << ".\n";
                std::ifstream diagnostics(scratch.dir / "export.log", std::ios::binary);
                char line[4096];
                // Only known messages can go on the page. KiCad includes local paths.
                source.diagnostic = "KiCad reported an export error.";
                for (int n = 0; n < 32 && diagnostics.getline(line, sizeof(line)); ++n) {
                    log << single_line(line) << '\n';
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
        auto ext = path.extension().string();
        for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (ext == ".glb") {
            SceneSource source;
            source.package = true;
            auto bytes = filter_scene(read_limited(path, max_scene), source, 0, log);
            LiveViewServer server;
            std::string error;
            Board package;
            package.name = "Package";
            if (!server.start(package, port, &error)) throw std::runtime_error(error);
            server.publish_scene(std::move(bytes));
            log << "Live viewer: " << server.url() << std::endl;
            open_browser(server.url(), log);
            while (!server.stop_requested() && !stop_requested()) std::this_thread::sleep_for(50ms);
            return kExitOk;
        }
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
        LiveBoardDetails details;
        if (pcb.stackup.board_thickness_um && *pcb.stackup.board_thickness_um > 0.0) {
            details.has_thickness = true;
            details.thickness_mm = *pcb.stackup.board_thickness_um / 1000.0;
        } else if (pcb.stackup.has_stackup) {
            double total_um = 0.0;
            bool ok = !pcb.stackup.copper_layers.empty();
            for (const auto& cl : pcb.stackup.copper_layers) {
                if (cl.thickness_um && *cl.thickness_um > 0.0) total_um += *cl.thickness_um;
                else ok = false;
            }
            for (const auto& dl : pcb.stackup.dielectrics) {
                if (dl.thickness_um && *dl.thickness_um > 0.0) total_um += *dl.thickness_um;
                else ok = false;
            }
            if (ok && total_um > 0.0) {
                details.has_thickness = true;
                details.thickness_mm = total_um / 1000.0;
            }
        }
        details.footprint_count = static_cast<int>(pcb.footprints.size());
        details.parts.reserve(pcb.footprints.size());
        for (const auto& fp : pcb.footprints) {
            LivePartInfo info;
            info.ref = fp.reference;
            info.value = fp.value;
            info.footprint = fp.library_id;
            info.mpn = fp.mpn;
            info.layer = fp.layer;
            info.dnp = fp.dnp;
            info.exclude_from_bom = fp.exclude_from_bom;
            info.x = fp.position_um.x;
            info.y = -fp.position_um.y;
            Box pbox;
            for (const auto& pad : fp.pads) {
                const Vec2 p_dsn{pad.position_um.x, -pad.position_um.y};
                const double hx = 0.5 * std::max(pad.size_um.x, 400.0);
                const double hy = 0.5 * std::max(pad.size_um.y, 400.0);
                pbox.add(Vec2{p_dsn.x - hx, p_dsn.y - hy});
                pbox.add(Vec2{p_dsn.x + hx, p_dsn.y + hy});
            }
            if (pbox.empty()) {
                info.x0 = info.x - 600.0;
                info.y0 = info.y - 600.0;
                info.x1 = info.x + 600.0;
                info.y1 = info.y + 600.0;
            } else {
                info.x0 = pbox.x0;
                info.y0 = pbox.y0;
                info.x1 = pbox.x1;
                info.y1 = pbox.y1;
            }
            details.parts.push_back(std::move(info));
        }
        LiveViewServer server;
        std::string error;
        if (!server.start(board, port, &error, &pcb)) throw std::runtime_error(error);
        server.set_board_details(std::move(details));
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
