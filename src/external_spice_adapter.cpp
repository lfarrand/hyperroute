// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/external_spice_adapter.hpp"
#include "kr/board_input.hpp"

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
        check(made, "Cannot create the private Xyce directory");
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

bool launch(const fs::path& dir, bool ng) {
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
    const std::string error = "Cannot isolate the SPICE process";
    SIZE_T bytes{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    Container app;
    const auto profile = dir.filename().wstring();
    HRESULT hr = CreateAppContainerProfile(profile.c_str(), profile.c_str(), profile.c_str(),
                                           nullptr, 0, &app.sid);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
        hr = DeriveAppContainerSidFromAppContainerName(profile.c_str(), &app.sid);
    } else if (SUCCEEDED(hr)) {
        app.name = profile;
    }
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
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = list;
    PROCESS_INFORMATION child{};
    std::wstring args = ng ? L"ngspice -n -b -o log -r raw deck" : L"Xyce -l run.log deck.cir";
    check(CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, FALSE,
                         EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, dir.c_str(),
                         &start.StartupInfo, &child) != 0, missing);
    CloseHandle(child.hThread);
    DWORD code{};
    const bool ok = WaitForSingleObject(child.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(child.hProcess, &code) && code == 0;
    CloseHandle(child.hProcess);
    return ok;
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

bool launch(const fs::path& dir, bool ng) {
    const std::string missing = ng ? "Cannot start ngspice. Check PATH." : "Cannot start Xyce. Check PATH.";
    const auto* path = std::getenv("PATH");
    check(path != nullptr, missing);
    std::istringstream paths(path);
    fs::path program;
    for (std::string base; std::getline(paths, base, ':');) {
        if (base.empty()) continue;
        const auto candidate = fs::absolute(base)/(ng ? "ngspice" : "Xyce");
        if (::access(candidate.c_str(), X_OK) == 0 && fs::is_regular_file(candidate)) {
            program = candidate;
            break;
        }
    }
    check(!program.empty(), missing);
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
    const auto pid = fork();
    if (pid < 0) throw std::runtime_error(missing);
    if (!pid) {
        if (chdir(dir.c_str()) != 0) _exit(126);
        const int fd = open("/dev/null", O_RDWR);
        if (fd < 0 || dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0) _exit(126);
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
        if (!offline()) _exit(126);
#elif defined(__APPLE__)
        for (int i = 3; i < max_fd; ++i) close(i);
#else
        _exit(126);
#endif
        execv(argv[0], argv.data());
        _exit(127);
    }
    int status{};
    while (waitpid(pid, &status, 0) < 0) check(errno == EINTR, "Cannot wait for the SPICE process");
    if (!WIFEXITED(status)) return false;
    check(WEXITSTATUS(status) != 126, "Cannot isolate the SPICE process");
    check(WEXITSTATUS(status) != 127, missing);
    return WEXITSTATUS(status) == 0;
}
#endif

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
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "* HyperRoute\n" << d.elements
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
    Workspace temp;
    std::ofstream deck(temp.dir/"deck.cir", std::ios::binary);
    deck << text;
    deck.close();
    check(deck.good(), "Cannot write the Xyce deck");
    const bool ok = launch(temp.dir, false);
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

bool run_isolated_ngspice(const fs::path& directory) {
    return launch(directory, true);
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
