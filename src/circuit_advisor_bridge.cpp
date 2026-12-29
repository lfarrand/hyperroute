// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/circuit_advisor_bridge.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr::activity {
namespace {

using Clock = std::chrono::steady_clock;
using Json = detail::JsonValue;
using Path = std::filesystem::path;
constexpr std::size_t input_limit = 16384, output_limit = 8192;

// Fixed interpreter program. Never import from a project, the working directory
// or even the helper directory. Execute exactly the two approved byte strings.
constexpr char bootstrap[] = R"py(
import hashlib, json, sys
from pathlib import Path
def offline(event, args):
    if event.startswith('socket.'):
        raise PermissionError('Offline only')
sys.addaudithook(offline)
def load(file):
    path, digest, version, terms = file
    path = Path(path)
    if version != 1 or terms != 'AGPL-3.0-or-later' or path.is_symlink() or not path.is_file():
        raise ValueError()
    with path.open('rb') as stream:
        code = stream.read(131073)
    if len(code) > 131072 or hashlib.sha256(code).hexdigest() != digest:
        raise ValueError()
    module = dict(__file__=str(path), __name__=path.stem)
    exec(compile(code, str(path), 'exec'), module)
    return module
try:
    data = sys.stdin.buffer.read(16385)
    if len(data) > 16384:
        raise ValueError()
    runtime, memory, model, tokenizer, library, project, source, revision, refs, digest, grants, excluded = json.loads(data)
    reader = load(memory)['CircuitMemory'](library, project, allow_read=grants, exclude_projects=excluded)
    reply = load(runtime)['inspector_reply'](reader, [runtime, model, tokenizer], source, revision, refs, digest)
    frame = json.dumps(reply, allow_nan=False).encode()
    if len(frame) > 8192:
        raise ValueError()
except Exception:
    frame = json.dumps(dict(reason='Advisor unavailable')).encode()
sys.stdout.buffer.write(frame)
)py";

CircuitAdvice refuse(std::string reason) {
    CircuitAdvice result;
    result.reason = std::move(reason);
    return result;
}

bool digest(const std::string& value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool local(const Path& path) {
    const auto& s = path.native();
    return path.is_absolute() && s.find(Path::value_type{}) == Path::string_type::npos &&
           !(s.size() >= 2 && (s[0] == '/' || s[0] == '\\') && (s[1] == '/' || s[1] == '\\'));
}

// Write only the fixed request schema. Refuse an oversized frame before launch.
struct Frame {
    std::string data;
    bool valid = true;

    void append(std::string_view s) {
        if (s.size() > input_limit - data.size()) valid = false;
        else data += s;
    }

    void string(std::string_view s) {
        append("\"");
        for (char c : s) {
            if (!valid || static_cast<unsigned char>(c) < 32) {
                valid = false;
                return;
            }
            if (c == '"' || c == '\\') append("\\");
            append({&c, 1});
        }
        append("\"");
    }

    void path(const Path& p) {
        const auto bytes = p.generic_u8string();
        string({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    }

    void file(const AdvisorFile& f) {
        if (!local(f.path) || !digest(f.sha256) || f.version != 1) valid = false;
        append("[");
        path(f.path);
        append(",");
        string(f.sha256);
        append(",1,");
        string(f.license);
        append("],");
    }

    void names(const std::vector<std::string>& values) {
        append("[");
        for (const auto& value : values) {
            if (&value != &values.front()) append(",");
            string(value);
        }
        append("],");
    }
};

Frame encode(const AdvisorManifest& m, const CircuitSelection& s) {
    Frame frame;
    frame.append("[");
    for (auto* f : {&m.runtime, &m.memory, &m.model, &m.tokenizer}) frame.file(*f);
    for (auto* p : {&s.library, &s.project, &s.facts, &s.revision}) {
        frame.path(*p);
        frame.append(",");
    }
    frame.names(s.refs);
    frame.string(s.revision_sha256);
    frame.append(",");
    frame.names(s.allow_read);
    frame.append("[");
    for (const auto& p : s.exclude_projects) {
        if (!local(p)) frame.valid = false;
        if (&p != &s.exclude_projects.front()) frame.append(",");
        frame.path(p);
    }
    frame.append("]]");
    return frame;
}

CircuitAdvice decode(std::string_view frame) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(frame).parse(root, error)) return refuse("Invalid advisor frame");
    auto& fields = root.obj_val;
    if (fields.size() == 1 && fields.contains("reason") && !fields.at("reason").str_val.empty())
        return refuse(fields.at("reason").str_val);
    if (fields.size() != 6) return refuse("Invalid advisor fields");
    CircuitAdvice result;
    result.check = fields["check"].str_val;
    result.explanation = fields["explanation"].str_val;
    result.without_example = fields["without_example"].str_val;
    result.refute_if = fields["refute_if"].str_val;
    for (const auto& id : fields["sources"].arr_val) {
        if (!digest(id.str_val)) return refuse("Invalid citation");
        result.sources.push_back(id.str_val);
    }
    for (const auto& condition : fields["prerequisites"].arr_val) {
        if (condition.str_val.empty()) return refuse("Invalid prerequisite");
        result.prerequisites.push_back(condition.str_val);
    }
    if (result.sources.size() != 2 || result.sources.front() == result.sources.back() ||
        (result.check != "ideal_divider" && result.check != "selected_pin_map") ||
        result.explanation.empty() || result.without_example.empty() ||
        result.refute_if.empty() || result.prerequisites.empty())
        return refuse("Incomplete advisor reply");
    result.verdict = CircuitAdvice::Verdict::verified;
    return result;
}

#ifdef _WIN32
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

CircuitAdvice exchange(const Path& python, const std::string& input, Clock::time_point deadline) {
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle reader, writer, child_in, child_out, job, process, thread;
    job.value = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation,
                                                &limits, sizeof(limits)) ||
        !CreatePipe(&child_in.value, &writer.value, &security, input_limit) ||
        !CreatePipe(&reader.value, &child_out.value, &security, output_limit + 1) ||
        !SetHandleInformation(writer.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0))
        return refuse("Cannot create private pipes");

    // One frame fits in each pipe. Close the input before starting the child.
    DWORD count = 0;
    if (!WriteFile(writer.value, input.data(), static_cast<DWORD>(input.size()), &count, nullptr) ||
        count != input.size()) return refuse("Cannot send request");
    CloseHandle(writer.value);
    writer.value = nullptr;

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = child_in.value;
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = child_out.value;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> buffer(size);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size))
        return refuse("Cannot isolate advisor");
    HANDLE inherited[] = {child_in.value, child_out.value};
    PROCESS_INFORMATION info{};
    std::wstring command = L"python -I -B -S -c \"";
    for (char c : std::string_view(bootstrap)) command += static_cast<wchar_t>(c);
    command += L'"';
    wchar_t environment[] = L"\0";
    const bool started = UpdateProcThreadAttribute(startup.lpAttributeList, 0,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr) &&
        CreateProcessW(python.c_str(), command.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT |
                       EXTENDED_STARTUPINFO_PRESENT, environment, nullptr, &startup.StartupInfo, &info);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!started) return refuse("Cannot start advisor");
    process.value = info.hProcess;
    thread.value = info.hThread;
    if (!AssignProcessToJobObject(job.value, process.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(process.value, 1);
        return refuse("Cannot isolate advisor");
    }
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    if (left.count() <= 0 || WaitForSingleObject(process.value, static_cast<DWORD>(left.count())) != WAIT_OBJECT_0)
        return refuse("Advisor timeout");
    DWORD code = 0, available = 0;
    if (!GetExitCodeProcess(process.value, &code) || code != 0 ||
        !PeekNamedPipe(reader.value, nullptr, 0, nullptr, &available, nullptr) ||
        !available || available > output_limit) return refuse("Invalid advisor output");
    std::string output(available, '\0');
    if (!ReadFile(reader.value, output.data(), available, &count, nullptr) || count != available)
        return refuse("Cannot read advisor");
    return decode(output);
}
#else
struct ChannelEnds {
    int fd[2] = {-1, -1};
    ~ChannelEnds() {
        for (int end : fd) if (end >= 0) close(end);
    }
};

CircuitAdvice exchange(const Path& python, const std::string& input, Clock::time_point deadline) {
    ChannelEnds pipes;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pipes.fd) != 0) return refuse("Cannot create private pipe");
    const auto [host, child] = pipes.fd;
#ifdef __APPLE__
    const int one = 1;
    if (setsockopt(host, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0)
        return refuse("Cannot configure pipe");
    constexpr int flags = MSG_DONTWAIT;
#else
    constexpr int flags = MSG_DONTWAIT | MSG_NOSIGNAL;
#endif
    // Queue the single bounded frame before launch. No blocking write or SIGPIPE.
    if (send(host, input.data(), input.size(), flags) != static_cast<ssize_t>(input.size()) ||
        shutdown(host, SHUT_WR) != 0) return refuse("Cannot send request");

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions)) return refuse("Cannot prepare advisor");
    if (posix_spawnattr_init(&attributes)) {
        posix_spawn_file_actions_destroy(&actions);
        return refuse("Cannot prepare advisor");
    }
    short spawn_flags = POSIX_SPAWN_SETPGROUP;
#ifdef __APPLE__
    spawn_flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    const bool ready = !posix_spawnattr_setflags(&attributes, spawn_flags) &&
        !posix_spawnattr_setpgroup(&attributes, 0) &&
        !posix_spawn_file_actions_adddup2(&actions, child, STDIN_FILENO) &&
        !posix_spawn_file_actions_adddup2(&actions, child, STDOUT_FILENO) &&
        !posix_spawn_file_actions_adddup2(&actions, child, STDERR_FILENO) &&
#ifdef __GLIBC__
        !posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#else
        !posix_spawn_file_actions_addclose(&actions, host) &&
        !posix_spawn_file_actions_addclose(&actions, child);
#endif
    char isolated[] = "-I", no_cache[] = "-B", no_site[] = "-S", code[] = "-c";
    std::string executable = python.string(), program = bootstrap;
    char* argv[] = {executable.data(), isolated, no_cache, no_site, code, program.data(), nullptr};
    char* env[] = {nullptr};
    pid_t pid = -1;
    const bool started = ready && !posix_spawn(&pid, python.c_str(), &actions, &attributes, argv, env);
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (!started) return refuse("Cannot start advisor");
    close(child);
    pipes.fd[1] = -1;
    int status = 0;
    for (;;) {
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) break;
        if (done < 0 && errno != EINTR) return refuse("Advisor wait failed");
        if (Clock::now() >= deadline) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            return refuse("Advisor timeout");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return refuse("Advisor failed");
    char output[output_limit + 1];
    const auto size = recv(host, output, sizeof(output), MSG_DONTWAIT);
    if (size <= 0 || size > static_cast<ssize_t>(output_limit))
        return refuse("Invalid advisor output");
    return decode({output, static_cast<std::size_t>(size)});
}
#endif

}  // namespace

CircuitAdvisorBridge::CircuitAdvisorBridge(AdvisorManifest manifest) : manifest_(std::move(manifest)) {}

CircuitAdvice CircuitAdvisorBridge::explain(const Inspector& inspector, CircuitSelection s,
                                            const Current& current, std::chrono::milliseconds timeout) const {
    if (!inspector.assistant_enabled() || s.allow_read.empty()) return refuse("Disabled");
    if (!current || current() != s) return refuse("Obsolete selection");
    if (timeout.count() <= 0 || timeout > std::chrono::seconds(12)) return refuse("Invalid timeout");
    const auto& selected = s.selected;
    if (selected.subject != Subject::footprint || selected.field != Field::pads ||
        !digest(selected.manifest) || !digest(s.revision_sha256) ||
        std::find(s.refs.begin(), s.refs.end(), selected.name) == s.refs.end())
        return refuse("Invalid selection");
    if (!local(manifest_.python) || !local(s.project) || !local(s.library) ||
        !local(s.facts) || !local(s.revision)) return refuse("Expected local files");
    const auto frame = encode(manifest_, s);
    if (!frame.valid) return refuse("Invalid advisor request");
    auto result = exchange(manifest_.python, frame.data, Clock::now() + timeout);
    if (!inspector.assistant_enabled() || current() != s) return refuse("Obsolete selection");
    return result;
}

}  // namespace kr::activity
