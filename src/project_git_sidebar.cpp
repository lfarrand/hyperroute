// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_git_sidebar.hpp"

#include "kr/gui_document.hpp"
#include "kr/design_time_machine.hpp"
#include "project_files.hpp"
#include "gui_runner.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr {
namespace {
namespace fs = std::filesystem;
LocalGitResult refuse(const std::string& reason) { return {-1, reason}; }

#ifdef __linux__
// Inherit the restriction in Git helpers too. Fail closed if the kernel cannot
// enforce it. The child inherits no Git environment overrides or input stream.
sock_filter rules[] = {BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
                       BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 1, 0),
                       BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_connect, 0, 1),
                       BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
                       BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};

#endif

#if defined(_WIN32) && defined(KR_LOCAL_GIT_EXE)
// Pass literal argv through the Windows C runtime. Never start cmd.exe or the Git launcher.
std::wstring quoted_arg(const std::string& value) {
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (auto c : gui_path(value).wstring()) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        out += c;
        slashes = 0;
    }
    out.append(2 * slashes, L'\\');
    return out + L'"';
}

LocalGitResult windows_git(const std::vector<std::string>& command) {
    const auto exe = gui_path(KR_LOCAL_GIT_EXE);
    if (!project_files::local(exe) || !fs::is_regular_file(exe)) return refuse("Local Git is unavailable.");
    std::wstring line;
    for (const auto& arg : command) {
        if (!line.empty()) line += L' ';
        line += quoted_arg(arg);
    }
    // No inherited Git configuration, transport, credentials or trace settings.
    wchar_t system[MAX_PATH]{};
    const auto size = GetWindowsDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH) return refuse("Cannot find Windows.");
    std::wstring env;
    for (const auto* setting : {L"GIT_ALLOW_PROTOCOL=", L"GIT_CONFIG_GLOBAL=NUL",
                                L"GIT_CONFIG_NOSYSTEM=1", L"GIT_NO_LAZY_FETCH=1",
                                L"GIT_TERMINAL_PROMPT=0", L"LC_ALL=C"})
        env.append(setting).push_back(0);
    env.append(L"SystemRoot=").append(system).push_back(0);

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE read_end{}, write_end{};
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) return refuse("Cannot open the Git pipe.");
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    Handle reader(read_end, CloseHandle), writer(write_end, CloseHandle);
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, 0, nullptr), CloseHandle);
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 2, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!bytes || !InitializeProcThreadAttributeList(list, 2, 0, &bytes))
        return refuse("Cannot prepare the offline Git policy.");
    using Attributes = std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                                       decltype(&DeleteProcThreadAttributeList)>;
    Attributes attributes(list, DeleteProcThreadAttributeList);
    DWORD policy = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
    HANDLE handles[] = {input.get(), writer.get()};
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY, &policy,
                                   sizeof(policy), nullptr, nullptr) ||
        !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                   sizeof(handles), nullptr, nullptr))
        return refuse("Cannot prevent Git helpers.");
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = input.get();
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = writer.get();
    start.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE,
                        DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                        env.data(), system, &start.StartupInfo, &process))
        return refuse("Cannot start local Git. Windows error " + std::to_string(GetLastError()));
    CloseHandle(process.hThread);
    Handle child(process.hProcess, CloseHandle);
    writer.reset();
    std::string output;
    char buffer[8192];
    DWORD n = 0, code = 0;
    while (ReadFile(reader.get(), buffer, sizeof buffer, &n, nullptr)) output.append(buffer, n);
    if (GetLastError() != ERROR_BROKEN_PIPE || WaitForSingleObject(child.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.get(), &code))
        return refuse("Cannot read the Git result.");
    if (code && output.empty() && code != 1) return refuse("Git exit code " + std::to_string(code));
    return {static_cast<int>(code), std::move(output)};
}
#endif

LocalGitResult git(const fs::path& root, std::vector<std::string> args) {
    const auto repo = root / ".git";
    if (!project_files::local(repo) || !fs::is_directory(repo))
        return refuse("Select a local repository root.");
    for (auto item : {"config", "config.worktree", "commondir", "HEAD", "index", "refs", "objects",
                      "objects/info", "objects/info/alternates"})
        if (project_files::linked(repo / item)) return refuse("Git metadata must not contain links.");
    if (fs::exists(repo / "commondir") || fs::exists(repo / "objects/info/alternates") ||
        fs::exists(repo / "config.worktree"))
        return refuse("Select a self-contained repository.");

    // A Git include can open an external file before Git checks the transport policy.
    std::ifstream config(repo / "config", std::ios::binary);
    if (!config) return refuse("Cannot read the local Git configuration.");
    for (std::string line; std::getline(config, line);) {
        for (auto& c : line)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (line.find("[include") != std::string::npos)
            return refuse("Offline Git refuses configuration includes.");
    }
    if (!config.eof()) return refuse("Cannot read the local Git configuration.");
    config.close();
#if defined(__linux__) || (defined(_WIN32) && defined(KR_LOCAL_GIT_EXE))
    std::vector<std::string> command{"git",
                                     "--no-pager",
                                     "--literal-pathspecs",
                                     "-C",
                                     gui_generic_path(root),
                                     "--git-dir=.git", "--work-tree=.",
                                     "-c", "core.attributesFile=/dev/null",
                                     "-c", "core.excludesFile=/dev/null",
                                     "-c", "core.untrackedCache=false",
                                     "-c",
                                     "core.hooksPath=/dev/null",
                                     "-c",
                                     "core.fsmonitor=false",
                                     "-c",
                                     "maintenance.auto=false",
                                     "-c",
                                     "gc.auto=0",
                                     "-c",
                                     "submodule.recurse=false",
                                     "-c",
                                     "protocol.allow=never"};
    command.insert(command.end(), args.begin(), args.end());
#endif
#if defined(_WIN32) && defined(KR_LOCAL_GIT_EXE)
    return windows_git(command);
#elif defined(__linux__)
    std::vector<char*> argv, env;
    for (auto& s : command) argv.push_back(s.data());
    argv.push_back(nullptr);
    std::vector<std::string> settings{"PATH=/usr/bin:/bin", "GIT_ALLOW_PROTOCOL=", "GIT_NO_LAZY_FETCH=1",
                                      "GIT_CONFIG_GLOBAL=/dev/null", "GIT_CONFIG_NOSYSTEM=1",
                                      "GIT_TERMINAL_PROMPT=0", "LC_ALL=C"};
    for (auto& s : settings) env.push_back(s.data());
    env.push_back(nullptr);

    sock_fprog program{static_cast<unsigned short>(std::size(rules)), rules};
    int fd[2];
    if (pipe2(fd, O_CLOEXEC) != 0) return refuse("Cannot open Git output pipe");
    auto child = fork();
    if (child == 0) {
        close(fd[0]);
        if (dup2(fd[1], STDOUT_FILENO) < 0 || dup2(fd[1], STDERR_FILENO) < 0 || close_range(3, ~0U, 0) != 0 ||
            prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
            prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) != 0)
            _exit(126);
        close(STDIN_FILENO);
        execve("/usr/bin/git", argv.data(), env.data());
        _exit(127);
    }
    close(fd[1]);
    std::string output;
    if (child > 0) {
        char buffer[8192];
        for (;;) {
            auto n = read(fd[0], buffer, sizeof buffer);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            output.append(buffer, static_cast<std::size_t>(n));
        }
    }
    close(fd[0]);
    int status = 0;
    pid_t waited;
    do {
        waited = child < 0 ? -1 : waitpid(child, &status, 0);
    } while (child > 0 && waited < 0 && errno == EINTR);
    if (waited < 0 || !WIFEXITED(status)) return refuse("Local Git process failed");
    if (WEXITSTATUS(status) == 126 && output.empty()) return refuse("Offline Git isolation failed");
    if (WEXITSTATUS(status) == 127 && output.empty()) return refuse("Git executable unavailable");
    return {WEXITSTATUS(status), std::move(output)};
#else
    (void)args;
    return refuse("Offline Git process isolation unavailable on this platform");
#endif
}

bool replace_attributes(const fs::path& path, const std::string& bytes, bool remove) {
    std::error_code ec;
    if (remove) return fs::remove(path, ec);
    auto tmp = path;
    tmp += ".lock";
#ifdef _WIN32
    std::FILE* out = nullptr;
    if (_wfopen_s(&out, tmp.c_str(), L"wbx")) return false;
#else
    auto* out = std::fopen(tmp.c_str(), "wbx");
#endif
    if (!out) return false;
    bool written = std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
    if (std::fclose(out) == 0 && written) {
        fs::rename(tmp, path, ec);
        if (!ec) return true;
    }
    fs::remove(tmp, ec);
    return false;
}
}  // namespace

ProjectGitSidebar::ProjectGitSidebar(fs::path root) : root_(fs::absolute(root)) {}

LocalGitResult ProjectGitSidebar::run(std::string_view action, const std::string& argument) const {
    if (argument.find('\0') != std::string::npos) return refuse("Invalid argument");
    if (action == "short-status")
        return git(root_, {"status", "--short", "--branch", "--ignore-submodules=all"});
    if (action == "status")
        return git(root_, {"status", "--porcelain=v2", "--branch", "--ignore-submodules=all"});
    if (action == "diff" || action == "staged-diff")
        return git(root_, {"diff", "--no-ext-diff", "--no-textconv", "--stat",
                           action == "diff" ? "--no-color" : "--cached", "--"});
    if (action == "branch") return git(root_, {"branch", "--list", "--format=%(refname:short)"});
    if (action == "add" || action == "stage" || action == "summary") {
        const auto path = gui_path(argument);
        if (argument.empty() || path.has_root_path() || argument.find(':') != std::string::npos ||
            std::find(path.begin(), path.end(), "..") != path.end() ||
            std::find(path.begin(), path.end(), ".git") != path.end() ||
            !project_files::local(root_ / path) || fs::is_directory(root_ / path))
            return refuse("Select one local project file.");
        if (action != "summary") return git(root_, {"add", "--", argument});
        auto head = git(root_, {"cat-file", "blob", "HEAD:" + gui_generic_path(path)});
        if (!head.ok()) return head;
        auto& before = head.output;
        std::ifstream in(root_ / path, std::ios::binary);
        if (!in) return refuse("Cannot read the project file.");
        std::string after{std::istreambuf_iterator<char>(in), {}};
        if (before == after) return {0, "Identical to HEAD."};
        auto revision = [&](std::string bytes) {
            history::Project project;
            if (path.extension() == ".kicad_pcb") project.board = std::move(bytes);
            else if (path.extension() == ".kicad_sch") project.schematic = std::move(bytes);
            else if (path.extension() == ".kicad_pro") project.project = std::move(bytes);
            else if (path.extension() == ".kicad_dru") project.rules = std::move(bytes);
            else throw std::invalid_argument("No design comparison for this file type.");
            return history::Revision(std::move(project));
        };
        try {
            auto diff = history::compare(revision(std::move(before)), revision(std::move(after)));
            return {0, diff.overlays.empty() ? "Other file data differs." : diff.summary};
        } catch (const std::exception& e) {
            return refuse("File differs. No design comparison. " + std::string(e.what()));
        }
    }
    if (action == "commit") return git(root_, {"commit", "--no-gpg-sign", "-m", argument});
    return refuse("Offline Git refuses remote or unsupported subcommand: " + std::string(action));
}

LocalGitResult ProjectGitSidebar::switch_branch(const std::string& branch, const GuiDocument& document,
                                                 bool schematic_dirty) const {
    if (document.dirty() || document.preview() || schematic_dirty)
        return refuse("Save or discard unsaved edits before you switch branches.");
    if (branch.starts_with('-') || branch.find('\0') != std::string::npos ||
        !git(root_, {"show-ref", "--verify", "--quiet", "refs/heads/" + branch}).ok())
        return refuse("Select an existing local branch.");
    return git(root_, {"switch", "--no-guess", "--no-recurse-submodules", "--", branch});
}

LocalGitResult ProjectGitSidebar::set_merge_driver(bool install, const std::string& executable) const {
    if (executable.empty() || executable.starts_with("//") ||
        executable.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._+-") !=
            std::string::npos)
        return refuse("Expected a local merge executable name or path");
    const std::string key = "merge.hyperroute-kicad.driver";
    const auto driver = executable + " %O %A %B";
    const auto current = git(root_, {"config", "--local", "--get-all", key});
    if (current.exit_code != 1 && !current.ok()) return current;
    if (current.ok() && current.output != driver + "\n") return refuse("Existing merge driver differs");
    const auto path = root_ / ".gitattributes";
    if (project_files::linked(path)) return refuse("Refusing symlinked attributes");
    const bool existed = fs::exists(path);
    if (existed && !fs::is_regular_file(path)) return refuse("Expected a regular attributes file");
    std::ifstream in(path, std::ios::binary);
    if (existed && !in) return refuse("Cannot read attributes");
    const std::string original{std::istreambuf_iterator<char>(in), {}};
    in.close();
    const std::string marker = "# BEGIN hyperroute semantic merge";
    const std::string block =
        "\n*.kicad_pcb merge=hyperroute-kicad\n*.kicad_sch merge=hyperroute-kicad\n# END hyperroute semantic merge\n";
    std::string next = original;
    bool remove = false;
    auto pos = original.find(marker);
    if (pos != std::string::npos) {
        bool created = original.compare(pos, marker.size() + 4, marker + " new") == 0;
        auto expected = marker + (created ? " new" : "") + block;
        if (original.compare(pos, expected.size(), expected) ||
            original.find(marker, pos + 1) != std::string::npos)
            return refuse("Merge attributes were edited");
        if (!install) {
            next.erase(pos, expected.size());
            if (pos && next[pos - 1] == '\n') next.erase(pos - 1, 1);
            remove = created && next.empty();
        }
    } else if (install) {
        next += (existed ? "\n" : "") + marker + (existed ? "" : " new") + block;
    }
    auto configure = [&](bool enable) {
        if (enable) return git(root_, {"config", "--local", key, driver});
        return git(root_, {"config", "--local", "--unset", key});
    };
    const bool changed = install != current.ok();
    if (changed) {
        auto result = configure(install);
        if (!result.ok()) return result;
    }
    if (next != original && !replace_attributes(path, next, remove)) {
        if (changed && !configure(!install).ok())
            return refuse("Cannot update attributes or restore local merge configuration");
        return refuse("Cannot update attributes");
    }
    return {0, {}};
}
}  // namespace kr
