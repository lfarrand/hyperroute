// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_git_sidebar.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <utility>

#ifdef __linux__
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
using Kind = ProjectFileKind;

Kind classify(std::string name) {
    for (auto& c : name)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    auto ext = fs::path(name).extension().string();
    if (ext == ".kicad_sch") return Kind::Schematic;
    if (ext == ".kicad_pcb") return Kind::Board;
    if (ext == ".kicad_dru" || ext == ".kicad_pro") return Kind::Rules;
    if (ext == ".hrjob") return Kind::Jobset;
    if (ext == ".drl" || ext == ".xln" || ext == ".exc" || ext == ".drill") return Kind::Drill;
    if (ext == ".gbr" || ext == ".ger" || ext == ".gerber" || ext == ".gbrjob" || ext == ".gm1" ||
        ext == ".gko" ||
        (ext.size() == 4 && ext.starts_with(".g") &&
         (ext[2] == 't' || ext[2] == 'b' || ext[2] == 'p' || ext[2] == 'l')))
        return Kind::Gerber;
    if (ext == ".bom" || name.find("bom") != std::string::npos) return Kind::Bom;
    if (ext == ".pos" || ext == ".cpl" || name.find("cpl") != std::string::npos ||
        name.find("pickplace") != std::string::npos || name.find("pnp") != std::string::npos)
        return Kind::Cpl;
    return Kind::Other;
}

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

LocalGitResult git(const fs::path& root, std::vector<std::string> args) {
    if (!fs::exists(root / ".git")) return refuse("Select a local repository root");
#ifdef __linux__
    std::vector<std::string> command{"git",
                                     "--no-pager",
                                     "--literal-pathspecs",
                                     "-C",
                                     root.string(),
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
    std::vector<char*> argv, env;
    for (auto& s : command) argv.push_back(s.data());
    argv.push_back(nullptr);
    std::vector<std::string> settings{"PATH=/usr/bin:/bin", "GIT_ALLOW_PROTOCOL=", "GIT_NO_LAZY_FETCH=1",
                                      "GIT_TERMINAL_PROMPT=0", "LC_ALL=C"};
    if (const auto* home = std::getenv("HOME")) settings.emplace_back(std::string("HOME=") + home);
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
    auto* out = std::fopen(tmp.string().c_str(), "wbx");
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

std::vector<ProjectEntry> project_tree(const fs::path& root) {
    std::vector<ProjectEntry> entries;
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        const auto name = it->path().filename().string();
        if (it->is_symlink() || name == ".git" || name == "build" || name == "out" || name == "CMakeFiles" ||
            name == "__pycache__" || name == ".cache" || name.starts_with("build-") ||
            name.starts_with("cmake-build-") || name.starts_with("~") || name.ends_with("~") ||
            name.ends_with(".tmp")) {
            it.disable_recursion_pending();
            continue;
        }
        entries.push_back(
            {it->path().lexically_relative(root), it->is_directory() ? Kind::Directory : classify(name)});
    }
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.relative_path.generic_string() < b.relative_path.generic_string();
    });
    return entries;
}

ProjectGitSidebar::ProjectGitSidebar(fs::path root) : root_(fs::absolute(root)) {}

LocalGitResult ProjectGitSidebar::run(std::string_view action, const std::string& argument,
                                      bool dirty) const {
    if (argument.find('\0') != std::string::npos) return refuse("Invalid argument");
    if (action == "status")
        return git(root_, {"status", "--porcelain=v2", "--branch", "--ignore-submodules=all"});
    if (action == "diff" || action == "staged-diff")
        return git(root_, {"diff", "--no-ext-diff", "--no-textconv", "--stat",
                           action == "diff" ? "--no-color" : "--cached", "--"});
    if (action == "branch") return git(root_, {"branch", "--list", "--format=%(refname:short)"});
    if (action == "checkout") {
        if (dirty) return refuse("Save or discard unsaved edits before switching branches");
        if (argument.starts_with('-') ||
            !git(root_, {"show-ref", "--verify", "--quiet", "refs/heads/" + argument}).ok())
            return refuse("Expected an existing local branch");
        return git(root_, {"switch", "--no-guess", "--no-recurse-submodules", "--", argument});
    }
    if (action == "add" || action == "stage") return git(root_, {"add", "--", argument});
    if (action == "commit") return git(root_, {"commit", "--no-gpg-sign", "-m", argument});
    return refuse("Offline Git refuses remote or unsupported subcommand: " + std::string(action));
}

LocalGitResult ProjectGitSidebar::set_merge_driver(bool install, const std::string& executable) const {
    if (executable.empty() ||
        executable.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._+-") !=
            std::string::npos)
        return refuse("Expected a local merge executable name or path");
    const std::string key = "merge.hyperroute.driver";
    const auto driver = executable + " %O %A %B";
    const auto current = git(root_, {"config", "--local", "--get-all", key});
    if (current.exit_code != 1 && !current.ok()) return current;
    if (current.ok() && current.output != driver + "\n") return refuse("Existing merge driver differs");
    const auto path = root_ / ".gitattributes";
    if (fs::is_symlink(path)) return refuse("Refusing symlinked attributes");
    const bool existed = fs::exists(path);
    if (existed && !fs::is_regular_file(path)) return refuse("Expected a regular attributes file");
    std::ifstream in(path, std::ios::binary);
    if (existed && !in) return refuse("Cannot read attributes");
    const std::string original{std::istreambuf_iterator<char>(in), {}};
    const std::string marker = "# BEGIN hyperroute semantic merge";
    const std::string block =
        "\n*.kicad_pcb merge=hyperroute\n*.kicad_sch merge=hyperroute\n# END hyperroute semantic merge\n";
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
