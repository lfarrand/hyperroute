// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/external_spice_adapter.hpp"
#include "kr/board_input.hpp"
#include "kr/milestone_tutorial_engine.hpp"
#include "kr/spice_execution_sandbox.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/resource.h>
#ifdef __APPLE__
#include <libproc.h>
#endif
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#endif

namespace kr::detail {
namespace {
namespace fs = std::filesystem;
using spice_sandbox::Options;
using spice_sandbox::Result;
using namespace std::chrono_literals;
using Words = std::vector<std::string>;

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Workspace {
    fs::path dir;
    Workspace() {
        std::random_device random;
        dir = fs::absolute(fs::temp_directory_path()) /
              ("kr-xyce-" + std::to_string(random()) + "-" + std::to_string(random()));
#ifdef _WIN32
        const bool made = fs::create_directory(dir);
#else
        const bool made = ::mkdir(dir.c_str(), 0700) == 0;
#endif
        check(made, "Cannot create the private SPICE directory");
    }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

#ifdef _WIN32
// A fresh AppContainer SID has no network capabilities. Give it access only
// to this run's files. The installed executable must be readable by apps.
struct Container {
    std::wstring name;
    PSID sid{};
    LPWSTR text{};
    PSECURITY_DESCRIPTOR security{};
    LPPROC_THREAD_ATTRIBUTE_LIST attributes{};
    ~Container() {
        if (attributes) DeleteProcThreadAttributeList(attributes);
        if (security) LocalFree(security);
        if (text) LocalFree(text);
        if (sid) FreeSid(sid);
        if (!name.empty()) DeleteAppContainerProfile(name.c_str());
    }
};

fs::path simulator(bool ng) {
    const std::string missing = ng ? "Cannot start ngspice. Check PATH." : "Cannot start Xyce. Check PATH.";
    std::wstring path(32768, L'\0'), program(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size()));
    check(n && n < path.size(), missing);
    auto find = [&](const wchar_t* name) {
        return SearchPathW(path.c_str(), name, nullptr, static_cast<DWORD>(program.size()), program.data(), nullptr);
    };
    DWORD size = find(ng ? L"ngspice_con.exe" : L"Xyce.exe");
    if (ng && !size) size = find(L"ngspice.exe");
    check(size && size < program.size(), missing);
    program.resize(size);
    return program;
}

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};

Result launch(const fs::path& program, const fs::path& dir, bool ng, const Options& options,
              std::stop_token stop = {}) {
    if (stop.stop_requested()) return {125, false, false};
    const std::string error = "Cannot isolate the SPICE process";
    SIZE_T bytes{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    Container app;
    std::random_device random;
    const auto profile = L"kr-spice-" + std::to_wstring(random()) + L"-" + std::to_wstring(random());
    HRESULT hr = CreateAppContainerProfile(profile.c_str(), profile.c_str(), profile.c_str(),
                                           nullptr, 0, &app.sid);
    if (SUCCEEDED(hr)) app.name = profile;
    check(SUCCEEDED(hr) && ConvertSidToStringSidW(app.sid, &app.text), error);
    const auto acl = std::wstring(L"D:P(A;OICI;FA;;;OW)(A;OICI;FA;;;") + app.text + L")S:(ML;OICI;NW;;;LW)";
    auto directory = dir.wstring();
    PACL access{}, label{};
    BOOL present{}, inherited{};
    check(ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &app.security, nullptr) &&
          GetSecurityDescriptorDacl(app.security, &present, &access, &inherited) && present &&
          GetSecurityDescriptorSacl(app.security, &present, &label, &inherited) && present &&
          SetNamedSecurityInfoW(directory.data(), SE_FILE_OBJECT,
              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
              nullptr, nullptr, access, label) == ERROR_SUCCESS, error);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    check(InitializeProcThreadAttributeList(list, 1, 0, &bytes) != 0, error);
    app.attributes = list;
    SECURITY_CAPABILITIES capabilities{};
    capabilities.AppContainerSid = app.sid;
    check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                    &capabilities, sizeof(capabilities), nullptr, nullptr) != 0, error);
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_JOB_MEMORY |
                                              JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                              JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = limits.JobMemoryLimit = static_cast<SIZE_T>(options.memory_bytes);
    check(job.value &&
              SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
          "Cannot set SPICE job limits");
    wchar_t system[MAX_PATH]{};
    const auto length = GetWindowsDirectoryW(system, MAX_PATH);
    check(length && length < MAX_PATH, error);
    std::wstring env = L"HOME=.";
    env += L'\0';
    env += L"LOCALAPPDATA=.";
    env += L'\0';
    env += L"NGSPICE_NO_INIT=1";
    env += L'\0';
    env += L"SystemRoot=";
    env += system;
    env += L'\0';
    env += L'\0';
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = list;
    PROCESS_INFORMATION child{};
    std::wstring args = L"\"" + program.wstring() + L"\"" +
                        (ng ? L" -n -b -o log -r raw deck" : L" -l run.log deck.cir");
    check(CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, FALSE,
                         EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED |
                             CREATE_UNICODE_ENVIRONMENT,
                         env.data(), dir.c_str(), &start.StartupInfo, &child) != 0, error);
    Handle process(child.hProcess), thread(child.hThread);
    if (!AssignProcessToJobObject(job.value, process.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(process.value, 126);
        throw std::runtime_error("Cannot contain SPICE process");
    }
    const auto deadline = std::chrono::steady_clock::now() + options.timeout;
    DWORD waited = WAIT_TIMEOUT;
    if (stop.stop_possible()) {
        for (;;) {
            if (stop.stop_requested()) {
                check(TerminateJobObject(job.value, 125) &&
                          WaitForSingleObject(process.value, INFINITE) == WAIT_OBJECT_0,
                      "Cannot stop cancelled job");
                return {125, false, false};
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                waited = WAIT_TIMEOUT;
                break;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            const DWORD slice = static_cast<DWORD>(std::min<long long>(std::max<long long>(left, 1), 5));
            waited = WaitForSingleObject(process.value, slice);
            if (waited != WAIT_TIMEOUT) break;
        }
    } else {
        waited = WaitForSingleObject(process.value, static_cast<DWORD>(options.timeout.count()));
    }
    if (waited == WAIT_TIMEOUT) {
        check(TerminateJobObject(job.value, 124) && WaitForSingleObject(process.value, INFINITE) == WAIT_OBJECT_0,
              "Cannot stop timed out job");
        return {124, true, false};
    }
    DWORD code{};
    check(waited == WAIT_OBJECT_0 && GetExitCodeProcess(process.value, &code), "Cannot wait for SPICE job");
    return {static_cast<int>(code), false, false};
}
#else
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
// Drop inherited descriptors before exec. Refuse socket creation and the
// asynchronous I/O interface that can create sockets without socket(2).
#ifdef __x86_64__
constexpr auto arch = AUDIT_ARCH_X86_64;
#else
constexpr auto arch = AUDIT_ARCH_AARCH64;
#endif
static sock_filter rules[] = {
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
    BPF_STMT(BPF_ALU | BPF_AND | BPF_K, 0x3fffffffU),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 2, 0),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_io_uring_setup, 1, 0),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)
};

bool offline() {
    sock_fprog program{static_cast<unsigned short>(std::size(rules)), rules};
    return syscall(SYS_close_range, 3U, ~0U, 0U) == 0 &&
           prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}
#endif

fs::path simulator(bool ng) {
    const std::string missing = ng ? "Cannot start ngspice. Check PATH." : "Cannot start Xyce. Check PATH.";
    const auto* path = std::getenv("PATH");
    check(path != nullptr, missing);
    std::istringstream paths(path);
    fs::path program;
    for (std::string base; std::getline(paths, base, ':');) {
        if (!fs::path(base).is_absolute()) continue;
        const auto candidate = fs::absolute(base)/(ng ? "ngspice" : "Xyce");
        if (::access(candidate.c_str(), X_OK) == 0 && fs::is_regular_file(candidate)) {
            program = candidate;
            break;
        }
    }
    check(!program.empty(), missing);
    return program;
}

Result launch(const fs::path& program, const fs::path& dir, bool ng, const Options& options,
              std::stop_token stop = {}) {
    if (stop.stop_requested()) return {125, false, false};
    Words args{program.string()};
    if (ng) args.insert(args.end(), {"-n", "-b", "-o", "log", "-r", "raw", "deck"});
    else args.insert(args.end(), {"-l", "run.log", "deck.cir"});
#ifdef __APPLE__
    args.insert(args.begin(), {"/usr/bin/sandbox-exec", "-p", "(version 1)(allow default)(deny network*)"});
#endif
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
#ifdef __APPLE__
    const auto max_fd = sysconf(_SC_OPEN_MAX);
    check(max_fd > 0, "Cannot isolate the SPICE process");
#endif
    char locale[] = "LC_ALL=C", home[] = "HOME=.", init[] = "NGSPICE_NO_INIT=1";
    char* env[] = {locale, home, init, nullptr};
    const auto deadline = std::chrono::steady_clock::now() + options.timeout;
    const auto pid = fork();
    check(pid >= 0, "Cannot fork SPICE child");
    if (!pid) {
        if (setpgid(0, 0) || chdir(dir.c_str())) _exit(126);
        const int fd = open("/dev/null", O_RDWR);
        if (fd < 0 || dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0) _exit(126);
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
        const rlimit limit{options.memory_bytes, options.memory_bytes};
        if (setrlimit(RLIMIT_DATA, &limit) || setrlimit(RLIMIT_AS, &limit) || !offline()) _exit(126);
#elif defined(__APPLE__)
        for (int i = 3; i < max_fd; ++i) close(i);
#else
        _exit(126);
#endif
        execve(argv[0], argv.data(), env);
        _exit(127);
    }
#ifdef __APPLE__
    unsigned missed = 0;
#endif
    for (;;) {
        int status{};
        struct rusage usage{};
        const auto done = wait4(pid, &status, WNOHANG, &usage);
        if (done == pid) {
#ifdef __APPLE__
            // Darwin reports peak RSS in bytes. This check also covers short runs.
            if (usage.ru_maxrss > static_cast<long>(options.memory_bytes)) return {124, false, true};
#endif
            check(!WIFEXITED(status) || (WEXITSTATUS(status) != 126 && WEXITSTATUS(status) != 127),
                  "Cannot isolate or execute SPICE child");
            return {WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status), false, false};
        }
        if (done < 0 && errno == EINTR) continue;
        check(done == 0, "Cannot wait for SPICE child");
        bool exceeded = false, missing = false;
#ifdef __APPLE__
        struct proc_taskinfo info{};
        if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &info, sizeof(info)) == sizeof(info)) {
            exceeded = info.pti_resident_size > options.memory_bytes;
        } else {
            rusage_info_v2 sample{};
            missing = proc_pid_rusage(pid, RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&sample)) != 0;
            exceeded = sample.ri_resident_size > options.memory_bytes;
        }
        // Darwin can withhold both samples during exec or exit. Retry after one poll.
        missed = missing ? missed + 1 : 0;
        missing = missed > 1;
#endif
        const bool cancelled = stop.stop_requested();
        const bool expired = std::chrono::steady_clock::now() >= deadline;
        if (cancelled || expired || exceeded || missing) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0)
                check(errno == EINTR, "Cannot reap SPICE child");
            check(!missing, "Cannot monitor SPICE memory");
            return {cancelled ? 125 : 124, !cancelled && expired, !cancelled && exceeded};
        }
        std::this_thread::sleep_for(2ms);
    }
}
#endif

void write_deck(const fs::path& path, const std::string& deck) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    out << deck;
    out.close();
}

std::string upper(std::string s) {
    for (auto& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

Words columns(const ExternalSpiceDeck& d) {
    Words names;
    if (d.mode == "dc") names.push_back(upper(d.source));
    if (d.mode == "ac") names.emplace_back("FREQ");
    if (d.mode == "tran") names.emplace_back("TIME");
    for (auto id : d.nodes) {
        const auto node = "(N" + std::to_string(id) + ")";
        if (d.mode == "ac") {
            names.push_back("VR" + node);
            names.push_back("VI" + node);
        } else names.push_back("V" + node);
    }
    return names;
}

std::string netlist(const ExternalSpiceDeck& d, const Words& names) {
    if (d.mode == "dc")
        check(d.source.size() > 1 && (d.source.front() == 'v' || d.source.front() == 'i') &&
              d.source.find_first_not_of("0123456789", 1) == d.source.npos, "Invalid Xyce source");
    if (d.mode == "ac")
        check(d.sweep == "dec" || d.sweep == "lin" || d.sweep == "oct", "Invalid Xyce sweep");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "* HyperRoute\n" << spice_sandbox::sanitize_elements(d.elements, d.roots)
        << ".OPTIONS DEVICE TEMP=27\n.OPTIONS NONLIN RELTOL=1e-6 ABSTOL=1e-12\n";
    if (d.mode == "op") out << ".OP";
    else if (d.mode == "dc") out << ".DC " << d.source << ' ' << d.start << ' ' << d.stop << ' ' << d.step;
    else if (d.mode == "ac") out << ".AC " << d.sweep << ' ' << d.step << ' ' << d.start << ' ' << d.stop;
    else if (d.mode == "tran")
        out << ".OPTIONS TIMEINT METHOD=GEAR MAXORD=1 RELTOL=1e-6 ABSTOL=1e-12\n.TRAN "
            << d.step << ' ' << d.stop << " 0 " << d.step;
    else throw std::runtime_error("Unsupported Xyce analysis: ." + d.mode);
    out << "\n.PRINT " << (d.mode == "op" ? "DC" : upper(d.mode))
        << " FORMAT=CSV PRECISION=17 FILE=result.csv";
    // Xyce adds frequency and time itself. Request the swept source explicitly.
    for (const auto& name : names)
        if (name != "TIME" && name != "FREQ") out << ' ' << name;
    return out.str() + "\n.END\n";
}

Words split(const std::string& line, bool csv) {
    std::istringstream input(line);
    input.imbue(std::locale::classic());
    Words fields;
    if (!csv) {
        for (std::string word; input >> word;) fields.push_back(word);
    } else {
        check(!line.ends_with(','), "Empty Xyce column");
        for (std::string word; std::getline(input, word, ',');) {
            const auto i = word.find_first_not_of(" \t\r");
            check(i != std::string::npos, "Empty Xyce column");
            fields.push_back(word.substr(i, word.find_last_not_of(" \t\r")-i+1));
        }
    }
    return fields;
}

template<class T>
T value(std::string_view s) {
    T v{};
    const auto end = s.data()+s.size();
    const auto [p, error] = kr::from_chars_portable(s.data(), end, v);
    check(error == std::errc{} && p == end && std::isfinite(v), "Invalid Xyce number");
    return v;
}

bool close_axis(double a, double b, double scale) {
    return std::abs(a-b) <= 1e-10 * std::max(std::abs(b), std::abs(scale));
}

void read_samples(std::istream& in, const ExternalSpiceDeck& d, Words names,
                  std::size_t count, SpiceResult& result) {
    const bool tran = d.mode == "tran";
    check(count > 0 && count <= (tran ? 4000000 : 100000) && result.probes.size() <= 8000000/count &&
          (tran || count == result.axis.size()), "Unexpected Xyce sample count");
    std::string line;
    check(static_cast<bool>(std::getline(in, line)), "Missing Xyce output");
    const bool csv = line.find(',') != std::string::npos;
    const auto header = split(upper(line), csv);
    const bool index = !header.empty() && header.front() == "INDEX";
    if (index) names.insert(names.begin(), "INDEX");
    check(header == names, "Incorrect Xyce columns");
    if (tran) result.axis.clear();
    for (std::size_t row = 0; row < count; ++row) {
        check(static_cast<bool>(std::getline(in, line)), "Incomplete Xyce output");
        const auto fields = split(line, csv);
        check(fields.size() == names.size(), "Incorrect Xyce row width");
        std::size_t i = 0;
        if (index) check(value<std::size_t>(fields.at(i++)) == row, "Incorrect Xyce row index");
        const auto next = [&] { return value<double>(fields.at(i++)); };
        if (tran) {
            const double t = next();
            check((row ? t > result.axis.back() : t == 0) && t <= d.stop, "Invalid Xyce time");
            result.axis.push_back(t);
        } else if (d.mode != "op") {
            const auto x = next();
            check(close_axis(x, result.axis[row], d.mode == "dc" ? d.step : 0) &&
                  (!row || (d.mode == "dc" && d.step < 0 ? x < result.axis[row-1] : x > result.axis[row-1])),
                  "Incorrect Xyce sweep axis");
            result.axis[row] = x;
        }
        for (auto& probe : result.probes) {
            const auto real = next();
            probe.samples.emplace_back(real, d.mode == "ac" ? next() : 0);
        }
    }
    check(!tran || result.axis.back() == d.stop, "Incomplete Xyce time interval");
    if (!csv && std::getline(in, line)) {
        if (line.ends_with('\r')) line.pop_back();
        check(line == "End of Xyce(TM) Simulation", "Unexpected Xyce footer");
    }
    in >> std::ws;
    check(in.eof() && !in.bad(), "Unexpected extra Xyce data");
}

struct Summary {
    std::string version;
    std::size_t accepted{}, rejected{}, linear{}, nonlinear{};
};

Summary summary(std::istream& log) {
    Summary s;
    std::map<std::string, std::size_t*> counts{
        {"Number Successful Steps Taken", &s.accepted}, {"Number Failed Steps Attempted", &s.rejected},
        {"Number Failed Linear Solves", &s.linear}, {"Number Nonlinear Convergence Failures", &s.nonlinear}};
    bool final = false;
    for (std::string line; std::getline(log, line);) {
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        line = line.substr(first, line.find_last_not_of(" \t\r")-first+1);
        const auto diagnostic = upper(line);
        if (diagnostic.find("WARNING") != std::string::npos || diagnostic.find("ERROR:") != std::string::npos ||
            diagnostic.find("ABORT") != std::string::npos || diagnostic.find("FATAL") != std::string::npos)
            throw std::runtime_error("Xyce: " + line);
        constexpr std::string_view prefix = "***** This is version ";
        if (line.starts_with(prefix)) {
            s.version = line.substr(prefix.size());
            check(s.version.starts_with("Xyce") && s.version.size() <= 128 &&
                  s.version.find_first_of("0123456789") != std::string::npos &&
                  s.version.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ._-") ==
                  std::string::npos, "Invalid Xyce version");
        }
        if (line == "***** Solution Summary *****") final = true;
        if (!final) continue;
        const auto colon = line.find(':');
        const auto it = counts.find(line.substr(0, colon));
        if (it == counts.end()) continue;
        const auto number = line.find_first_not_of(" \t", colon+1);
        check(colon != std::string::npos && number != std::string::npos, "Missing Xyce count");
        *it->second = value<std::size_t>(line.substr(number));
        counts.erase(it);
    }
    check(log.eof() && !log.bad() && !s.version.empty() && counts.empty(), "Incomplete Xyce solution summary");
    return s;
}
}  // namespace

// The shared tokenizer discards parentheses and commas. Check them first so
// a malformed source or a directive such as .op() cannot turn into a valid card.
void check_xyce_syntax(std::string_view input) {
    std::istringstream lines{std::string(input)};
    for (std::string line; std::getline(lines, line);) {
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '*') continue;
        if (upper(line.substr(first, 6)) == ".NOISE")
            throw std::runtime_error("Unsupported Xyce analysis: .noise");
        for (auto i = line.find(','); i != std::string::npos; i = line.find(',', i+1)) {
            const auto before = line.find_last_not_of(" \t", i-1), after = line.find_first_not_of(" \t\r", i+1);
            check(i > first && before != std::string::npos && line[before] != '(' && after != std::string::npos &&
                  line[after] != ',' && line[after] != ')', "Empty Xyce argument");
        }
        const auto open = line.find('('), close = line.find(')');
        if (open == std::string::npos && close == std::string::npos) continue;
        const std::string bad = "Invalid Xyce parentheses";
        check(open > 0 && open < close && close != std::string::npos && line.find('(', open+1) == std::string::npos &&
              line.find(')', close+1) == std::string::npos, bad);
        const auto key = line.find_last_not_of(" \t", open-1);
        check(key != std::string::npos && key >= 4 && upper(line.substr(key-4, 5)) == "PULSE" &&
              (key == 4 || line[key-5] == ' ' || line[key-5] == '\t'), bad);
    }
}

ExternalSpiceReport run_xyce(const ExternalSpiceDeck& d, SpiceResult& result) {
    const auto names = columns(d);
    const auto text = netlist(d, names);
    check(text.size() <= spice_sandbox::input_limit, "Xyce deck too large");
    Workspace temp;
    write_deck(temp.dir/"deck.cir", text);
    const bool ok = launch(simulator(false), temp.dir, false, {}).success();
    std::ifstream log(temp.dir/"run.log");
    check(ok || log.good(), "Xyce exited unsuccessfully");
    const auto s = summary(log);
    check(ok, "Xyce exited unsuccessfully");
    std::ifstream output(temp.dir/"result.csv");
    read_samples(output, d, names, s.accepted, result);
    const std::string limits = d.mode == "tran" ? R"(,"limits":{"rms_v":0.001,"peak_v":0.005})" : "";
    return {s.version, R"(,"command":["Xyce","-l","run.log","deck.cir"],"netlist_sha256":")" +
                input_sha256(text) + '"' + limits,
            R"(,"rejected_steps":)" + std::to_string(s.rejected) +
            R"(,"failed_linear_solves":)" + std::to_string(s.linear) +
            R"(,"nonlinear_convergence_failures":)" + std::to_string(s.nonlinear)};
}

bool run_compiled_ngspice(const fs::path& directory, std::string_view cards,
                          bool sparse, const std::vector<std::size_t>& probes,
                          std::stop_token stop) {
    if (stop.stop_requested()) return false;
    auto deck = spice_sandbox::sanitize(cards, {});
    std::string header = sparse ? ".option sparse" : ".option klu";
    header += " reltol=1e-6 abstol=1e-12 vntol=1e-9 method=gear maxord=1 temp=27 filetype=ascii\n"
              ".control\nversion\n.endc\n";
    if (!probes.empty()) {
        header += ".save";
        for (const auto id : probes) header += id ? " v(n" + std::to_string(id) + ")" : " v(0)";
        header += '\n';
    }
    check(header.size() <= spice_sandbox::input_limit - deck.size(), "SPICE deck too large");
    deck.insert(deck.find('\n') + 1, header);
    write_deck(directory/"deck", deck);
    return launch(simulator(true), directory, true, {}, stop).success();
}

bool run_isolated_ngspice(const fs::path& directory) {
    const auto root = fs::absolute(directory);
    const auto input = spice_sandbox::read_deck(root);
    // Only the fixed tutorial can request its two trace files.
    const auto tutorial = kr::tutorial::rc_netlist();
    const auto deck = input == tutorial ? tutorial : spice_sandbox::sanitize(input, {{root}});
    Workspace temp;
    write_deck(temp.dir/"deck", deck);
    const auto result = launch(simulator(true), temp.dir, true, {});
    for (const auto* name : {"log", "raw", "ac.dat", "tran.dat"}) {
        if (fs::exists(temp.dir/name)) fs::copy_file(temp.dir/name, directory/name);
    }
    return result.success();
}

std::string xyce_comparisons(const std::function<std::string(const std::string&)>& compare) {
    std::string json = R"(,"comparisons":{)";
    for (const std::string engine : {"native", "ngspice"}) {
        json += engine == "native" ? R"("native":)" : R"(,"ngspice":)";
        try {
            json += compare(engine);
        } catch (const std::runtime_error& e) {
            json += std::string_view(e.what()).starts_with("Cannot start ngspice") ?
                R"({"verdict":"unavailable"})" : R"({"verdict":"failed"})";
        }
    }
    return json + '}';
}

std::string sweep_deltas(const SpiceResult& reference, const SpiceResult& candidate) {
    const auto n = candidate.axis.size();
    if (reference.axis.size() != n) return R"({"verdict":"different_grid"})";
    for (std::size_t i = 0; i < n; ++i)
        if (!close_axis(reference.axis[i], candidate.axis[i], n > 1 ? candidate.axis[1]-candidate.axis[0] : 0))
            return R"({"verdict":"different_grid"})";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << R"({"verdict":"compared","probes":[)";
    for (std::size_t j = 0; j < candidate.probes.size(); ++j) {
        const auto& probe = candidate.probes[j];
        double peak = 0, norm = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const auto error = std::abs(reference.probes.at(j).samples.at(i)-probe.samples.at(i));
            peak = std::max(peak, error);
            norm = std::hypot(norm, error);
        }
        check(std::isfinite(norm), "Non-finite Xyce comparison");
        out << (j ? "," : "") << R"({"node":)" << std::quoted(probe.node)
            << R"(,"rms_v":)" << norm/std::sqrt(static_cast<double>(n)) << R"(,"peak_v":)" << peak << '}';
    }
    return out.str() + "]}";
}

std::string transient_deltas(const TransientRecord& reference, const TransientRecord& candidate) {
    const TransientLimits limits{{TransientDifference::engine, TransientDifference::version,
                                  TransientDifference::solver}, 1e-3, 5e-3, {}};
    return transient_equivalence_check(reference, candidate, limits).json;
}

}  // namespace kr::detail

namespace kr::spice_sandbox {
Result run(const std::filesystem::path& executable, const std::filesystem::path& directory,
           std::string_view cards, const Options& options) {
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;
    using detail::check;
    check(options.memory_bytes && options.memory_bytes <= memory_limit && options.timeout > 0ms &&
              options.timeout <= 24h,
          "Invalid process limits");
    check(executable.is_absolute() && fs::is_regular_file(executable) && directory.is_absolute(),
          "Expected absolute SPICE paths");
    const auto deck = sanitize(cards, options);
#ifdef _WIN32
    const bool made = fs::create_directory(directory);
#else
    const bool made = ::mkdir(directory.c_str(), 0700) == 0;
#endif
    check(made, "SPICE workspace must be fresh");
    detail::write_deck(directory / "deck", deck);
    return detail::launch(executable, directory, true, options);
}
} // namespace kr::spice_sandbox
