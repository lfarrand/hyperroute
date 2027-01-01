// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/serdes_com.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <functional>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <limits>
#include <numbers>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#ifdef __linux__
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace kr {
namespace {
using Complex = std::complex<double>;
using Spectrum = std::vector<Complex>;
using Trace = std::vector<double>;
constexpr double pi = std::numbers::pi;

void check(bool condition, const char* reason) {
    if (!condition) throw std::invalid_argument(std::string("SerDes: ") + reason);
}

double db(double magnitude) {
    return 20 * std::log10(std::max(magnitude, 1e-15));
}

// Positive definiteness of (1 + tolerance) I - S* S checks every incident
// wave combination, including coherent excitations on different lanes.
void passive(const Spectrum& s, std::size_t n) {
    Spectrum l(n*n);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            Complex a = i == j ? 1.00000001 : 0;
            for (std::size_t k = 0; k < n; ++k) a -= std::conj(s[k*n+i]) * s[k*n+j];
            for (std::size_t k = 0; k < j; ++k) a -= l[i*n+k] * std::conj(l[j*n+k]);
            if (i == j) {
                check(a.real() > 0, "non-passive scattering matrix");
                l[i*n+j] = std::sqrt(a.real());
            } else {
                l[i*n+j] = a / l[j*n+j];
            }
        }
    }
}

struct Table {
    double z0{}, df{};
    bool extrapolated{};
    std::vector<Spectrum> rows;
};

Table read_table(std::string_view bytes, std::size_t n) {
    check(bytes.size() <= 64*1024*1024, "Touchstone size limit");
    std::istringstream input{std::string(bytes)};
    Table table;
    double scale = 0, first = 0;
    std::string format;
    Trace hz;
    std::size_t pos = 0;
    for (std::string line; std::getline(input, line);) {
        line.resize(std::min(line.find('!'), line.size()));
        for (auto& c : line)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a'-'A'));
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        if ((row >> std::ws).eof()) continue;
        if (row.peek() == '#') {
            row.get();
            std::string unit, type, r;
            check(!scale && (row >> unit >> type >> format >> r >> table.z0) &&
                  (row >> std::ws).eof() && type == "s" && r == "r" && table.z0 > 0 &&
                  (format == "ri" || format == "ma" || format == "db"), "invalid Touchstone options");
            if (unit == "hz") scale = 1;
            if (unit == "khz") scale = 1e3;
            if (unit == "mhz") scale = 1e6;
            if (unit == "ghz") scale = 1e9;
            check(scale > 0, "unknown frequency unit");
            continue;
        }
        check(scale > 0, "missing Touchstone options");
        while (!(row >> std::ws).eof()) {
            double x{};
            check(static_cast<bool>(row >> x) && std::isfinite(x), "invalid Touchstone number");
            if (!pos) {
                check(x >= 0 && x*scale <= 1e18 && hz.size() <= 32768 &&
                      hz.size()*n*n < 2000000, "frequency or table size out of range");
                hz.push_back(x*scale);
                table.rows.emplace_back();
            } else if (pos % 2) {
                first = x;
            } else {
                Complex value{first, x};
                if (format != "ri") {
                    const double mag = format == "ma" ? first : std::pow(10., first/20);
                    check(mag >= 0 && mag <= 1.000001, "invalid or non-passive magnitude");
                    value = std::polar(mag, std::remainder(x, 360.) * (pi/180));
                }
                check(std::abs(value) <= 1.000001, "non-passive coefficient");
                table.rows.back().push_back(value);
            }
            pos = (pos + 1) % (1 + 2*n*n);
            check(pos || (row >> std::ws).eof(), "extra data after scattering matrix");
        }
    }
    check(!pos && hz.size() >= 5, "incomplete frequency sweep");
    // Some DC-inclusive sweeps use a small positive frequency to avoid
    // singular device equations. Project that bin onto the real axis.
    if (hz.front() > 0 && hz.front() < 1e-6*hz[1]) {
        hz.front() = 0;
        for (auto& x : table.rows.front()) {
            check(std::abs(x.imag()) < 1e-5, "unresolved near-DC phase");
            x = x.real();
        }
        table.extrapolated = true;
    }
    table.df = (hz.back()-hz.front())/static_cast<double>(hz.size()-1);
    check(table.df >= 1e-6, "invalid frequency spacing");
    const double offset = std::round(hz.front()/table.df);
    check(offset <= 64 && offset <= 0.25*static_cast<double>(hz.size()), "insufficient low-frequency data");
    const auto missing = static_cast<std::size_t>(offset);
    table.df = hz.back()/static_cast<double>(hz.size()-1+missing);
    for (std::size_t i = 0; i < hz.size(); ++i)
        check(std::abs(hz[i]/table.df - static_cast<double>(i + missing)) < 1e-5,
              "expected uniform frequencies on the DC grid");
    if (missing) {
        table.extrapolated = true;
        table.rows.insert(table.rows.begin(), missing, Spectrum(n*n));
        // Extrapolate the unwrapped phase to the closest real DC polarity.
        // The first measured magnitude is held flat over the missing bins.
        for (std::size_t i = 0; i < n*n; ++i) {
            const auto a = table.rows[missing][i], b = table.rows[missing+1][i];
            const double slope = std::arg(b*std::conj(a));
            const double dc = pi*std::round((std::arg(a)-offset*slope)/pi);
            const double delta = std::remainder(std::arg(a)-dc-offset*slope, 2*pi);
            for (std::size_t j = 0; j < missing; ++j)
                table.rows[j][i] = std::polar(std::abs(a), dc+static_cast<double>(j)*(slope+delta/offset));
        }
    }
    for (const auto& x : table.rows.front()) check(std::abs(x.imag()) < 1e-9, "complex DC");
    for (const auto& s : table.rows) passive(s, n);
    return table;
}

void fft(Spectrum& a, int sign) {
    const auto n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        auto bit = n/2;
        while (j & bit) { j ^= bit; bit >>= 1; }
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t m = 1; m < n; m *= 2) {
        Spectrum weights(m);
        for (std::size_t j = 0; j < m; ++j)
            weights[j] = std::polar(1., sign*pi*static_cast<double>(j)/static_cast<double>(m));
        for (std::size_t base = 0; base < n; base += 2*m) {
            for (std::size_t j = 0; j < m; ++j) {
                const auto i = base+j;
                const auto t = a[i+m]*weights[j];
                a[i+m] = a[i]-t;
                a[i] += t;
            }
        }
    }
}

// Bluestein's identity preserves arbitrary uniform grids without interpolating
// phase or changing the delay window. DC and Nyquist occur only once.
Trace inverse(Spectrum bins) {
    const auto n = 2*(bins.size()-1);
    bins.resize(n);
    for (std::size_t i = 1; i < n/2; ++i) bins[n-i] = std::conj(bins[i]);
    if (std::has_single_bit(n)) {
        fft(bins, 1);
    } else {
        const auto m = std::bit_ceil(2*n-1);
        Spectrum a(m), b(m), chirp(n);
        for (std::size_t i = 0; i < n; ++i) {
            chirp[i] = std::polar(1., pi*static_cast<double>((i*i)%(2*n))/static_cast<double>(n));
            a[i] = bins[i]*chirp[i];
            b[i] = std::conj(chirp[i]);
            if (i) b[m-i] = b[i];
        }
        fft(a, -1);
        fft(b, -1);
        for (std::size_t i = 0; i < m; ++i) a[i] *= b[i];
        fft(a, 1);
        for (std::size_t i = 0; i < n; ++i) bins[i] = a[i]*chirp[i]/static_cast<double>(m);
    }
    Trace result;
    for (auto x : bins) result.push_back(x.real()/static_cast<double>(n));
    return result;
}

// ILD relative to a least-squares fit in 1, sqrt(f), f, f^2. Orthogonalize
// on the measured grid so no poorly scaled normal equations are needed.
void fit_loss(std::vector<SerdesFrequency>& grid) {
    std::vector<Trace> basis;
    for (auto& p : grid) p.ild_db = p.insertion_loss_db;
    for (double exponent : {0., 0.5, 1., 2.}) {
        Trace v;
        for (const auto& p : grid) v.push_back(std::pow(p.hz/grid.back().hz, exponent));
        for (const auto& u : basis) {
            const double projection = std::inner_product(v.begin(), v.end(), u.begin(), 0.);
            for (std::size_t i = 0; i < v.size(); ++i) v[i] -= projection*u[i];
        }
        const double norm = std::sqrt(std::inner_product(v.begin(), v.end(), v.begin(), 0.));
        double c = 0;
        for (std::size_t i = 0; i < v.size(); ++i) {
            v[i] /= norm;
            c += grid[i].ild_db*v[i];
        }
        for (std::size_t i = 0; i < v.size(); ++i) grid[i].ild_db -= c*v[i];
        basis.push_back(std::move(v));
    }
}

Trace pulse(const Trace& h, unsigned samples) {
    Trace out(h.size()+samples-1);
    double sum = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i < h.size()) sum += h[i];
        if (i >= samples) sum -= h[i-samples];
        out[i] = sum;
    }
    return out;
}
}  // namespace

SerdesChannel SerdesChannel::read(std::string_view bytes, std::vector<SerdesPair> pairs,
                                   double max_negative_energy_fraction) {
    check(max_negative_energy_fraction >= 0 && max_negative_energy_fraction <= 0.1,
          "invalid negative-time energy limit");
    check(!pairs.empty() && pairs.size() <= 16 && pairs.size()%2 == 0, "incomplete lane map");
    const auto n = pairs.size()*2;
    std::set<unsigned> used;
    for (auto p : pairs)
        for (auto pin : {p.positive, p.negative})
            check(pin && pin <= n && used.insert(pin).second, "invalid or duplicate port");
    const auto table = read_table(bytes, n);
    SerdesChannel out;
    out.pairs_ = pairs;
    out.digest_ = input_sha256(bytes);
    out.z0_ = table.z0;
    out.tolerance_ = max_negative_energy_fraction;
    out.extrapolated_ = table.extrapolated;
    out.dt_ = 0.5/(table.df*static_cast<double>(table.rows.size()-1));
    // Check every single-ended path, even an aggressor with no differential gain.
    for (std::size_t k = 0; k < n*n; ++k) {
        Spectrum bins;
        for (const auto& row : table.rows) bins.push_back(row[k]);
        const auto h = inverse(std::move(bins));
        double total = 0, negative = 0;
        for (std::size_t i = 0; i < h.size(); ++i) {
            total += h[i]*h[i];
            if (i >= h.size()/2) negative += h[i]*h[i];
        }
        if (total > 1e-24) out.negative_ = std::max(out.negative_, negative/total);
    }
    check(out.negative_ <= out.tolerance_, "acausal or time-aliased response");
    std::vector<Spectrum> paths(pairs.size()-1);
    for (const auto& row : table.rows) {
        auto mode = [&](SerdesPair to, SerdesPair from, double sign = -1) {
            auto differential = [&](unsigned i) {
                return row[(i-1)*n+from.positive-1] - row[(i-1)*n+from.negative-1];
            };
            return (differential(to.positive) + sign*differential(to.negative))*0.5;
        };
        auto& point = out.frequencies_.emplace_back();
        point.hz = table.df*static_cast<double>(out.frequencies_.size()-1);
        point.sdd21 = mode(pairs[1], pairs[0]);
        point.sdd11 = mode(pairs[0], pairs[0]);
        point.scd21 = mode(pairs[1], pairs[0], 1);
        point.insertion_loss_db = -db(std::abs(point.sdd21));
        point.return_loss_db = -db(std::abs(point.sdd11));
        paths[0].push_back(point.sdd21);
        double power = 0;
        for (std::size_t i = 2; i < pairs.size(); i += 2) {
            const auto far = mode(pairs[1], pairs[i]), near = mode(pairs[1], pairs[i+1]);
            point.next.push_back(near);
            point.fext.push_back(far);
            paths[i-1].push_back(near);
            paths[i].push_back(far);
            power += std::norm(near) + std::norm(far);
        }
        if (power > 0) point.icr_db = db(std::abs(point.sdd21)) - db(std::sqrt(power));
    }
    fit_loss(out.frequencies_);
    out.impulse_ = inverse(std::move(paths[0]));
    for (std::size_t i = 1; i < paths.size(); ++i)
        out.coupling_.push_back({inverse(std::move(paths[i])),
            i%2 ? CrosstalkEnd::near_end : CrosstalkEnd::far_end, out.digest_});
    return out;
}

void SerdesChannel::add_aggressor(const SerdesChannel& path, CrosstalkEnd end) {
    check(this != &path && path.coupling_.empty() && coupling_.size() < 16 &&
          (end == CrosstalkEnd::near_end || end == CrosstalkEnd::far_end) &&
          path.dt_ == dt_ && path.z0_ == z0_ && path.impulse_.size() == impulse_.size() &&
          path.negative_ <= tolerance_, "incompatible coupling measurement");
    for (std::size_t i = 0; i < frequencies_.size(); ++i) {
        auto& p = frequencies_[i];
        (end == CrosstalkEnd::near_end ? p.next : p.fext).push_back(path.frequencies_[i].sdd21);
        double power = 0;
        for (const auto& x : p.next) power += std::norm(x);
        for (const auto& x : p.fext) power += std::norm(x);
        if (power > 0) p.icr_db = db(std::abs(p.sdd21))-db(std::sqrt(power));
    }
    negative_ = std::max(negative_, path.negative_);
    extrapolated_ = extrapolated_ || path.extrapolated_;
    coupling_.push_back({path.impulse_, end, path.digest_});
}

std::vector<double> SerdesChannel::single_bit_response(unsigned samples_per_ui) const {
    check(samples_per_ui && samples_per_ui <= impulse_.size()/2, "invalid UI");
    return pulse(impulse_, samples_per_ui);
}

namespace {
// Strip AMI line comments only outside quoted values. Limit nesting before
// invoking the shared S-expression reader, and disallow its DSN quote directive.
SNode ami_tree(std::string_view bytes) {
    check(!bytes.empty() && bytes.size() <= 65536, "AMI input size");
    std::string text;
    bool quoted = false, comment = false;
    int depth = 0;
    for (char c : bytes) {
        check(c != '\0', "embedded NUL");
        if (c == '\r' || c == '\n') comment = false;
        if (c == '|' && !quoted) comment = true;
        if (comment) continue;
        if (c == '"') quoted = !quoted;
        if (!quoted && c == '(') check(++depth <= 16, "AMI tree too deep");
        if (!quoted && c == ')') check(--depth >= 0, "unbalanced AMI tree");
        text += c;
    }
    check(!quoted && !depth, "unterminated AMI input");
    return parse_sexpr(text);
}

void fields(const SNode& node, const std::set<std::string>& allowed) {
    std::set<std::string> names;
    check(!node.head().empty() && node.head() != "string_quote", "invalid AMI node");
    for (std::size_t i = 1; i < node.size(); ++i) {
        const auto& name = node.items[i].head();
        check(!name.empty() && (allowed.empty() || allowed.contains(name)) &&
              names.insert(name).second, "unsupported or duplicate AMI field");
        if (name == "Description")
            check(node.items[i].size() == 2 && node.items[i].items[1].quoted, "invalid description");
    }
}

const std::string& scalar(const SNode& node, const char* key) {
    const auto* child = node.find(key);
    check(child && child->size() == 2, "missing or non-scalar AMI attribute");
    return child->atom_at(1);
}

double numeric(const std::string& word) {
    double x{};
    const auto* end = word.data()+word.size();
    const auto [ptr, error] = kr::from_chars_double(word.data()+word.starts_with('+'), end, x);
    check(error == std::errc{} && ptr == end && std::isfinite(x), "invalid AMI number");
    return x;
}

double parameter(const SNode& node) {
    fields(node, {"Usage","Type","Value","Range","List","Default","Description"});
    check((scalar(node,"Usage") == "In" || scalar(node,"Usage") == "InOut") &&
          scalar(node,"Type") == "Float", "expected floating input");
    const auto* range = node.find("Range");
    const auto* list = node.find("List");
    check((range != nullptr) + (list != nullptr) + (node.find("Value") != nullptr) == 1,
          "expected one AMI format");
    if (range) {
        check(range->size() == 4 && !node.find("Default"), "invalid range");
        const double value = numeric(range->atom_at(1));
        check(numeric(range->atom_at(2)) <= value && value <= numeric(range->atom_at(3)),
              "AMI default outside range");
        return value;
    }
    if (list) {
        const double value = numeric(scalar(node,"Default"));
        bool found = false;
        for (std::size_t i = 1; i < list->size(); ++i)
            if (numeric(list->atom_at(i)) == value) found = true;
        check(found, "AMI default outside list");
        return value;
    }
    check(!node.find("Default"), "ambiguous AMI default");
    return numeric(scalar(node,"Value"));
}

SNode apply_ami(std::string_view bytes, SerdesSettings& s) {
    auto root = ami_tree(bytes);
    fields(root, {"Reserved_Parameters","Model_Specific","Description"});
    const auto* reserved = root.find("Reserved_Parameters");
    check(reserved && reserved->find("AMI_Version"), "missing AMI version");
    fields(*reserved, {"AMI_Version","Init_Returns_Impulse","GetWave_Exists"});
    for (std::size_t i = 1; i < reserved->size(); ++i) {
        const auto& p = reserved->items[i];
        fields(p, {"Usage","Type","Value","Description"});
        check(scalar(p,"Usage") == "Info", "reserved parameter usage");
        if (p.head() == "AMI_Version") {
            check(scalar(p,"Type") == "String" && scalar(p,"Value") == "7.2", "expected AMI 7.2");
        } else {
            const bool init = p.head() == "Init_Returns_Impulse";
            check(scalar(p,"Type") == "Boolean" && scalar(p,"Value") == (init ? "True" : "False"),
                  "reference model supports Init only");
        }
    }
    if (const auto* model = root.find("Model_Specific")) {
        fields(*model, {"TX_FFE","RX_DFE","CTLE_Zero_Hz","CTLE_Pole_Hz","Description"});
        for (const auto& [name, taps] :
             {std::pair{"TX_FFE", &s.ffe}, std::pair{"RX_DFE", &s.dfe_limits}}) {
            if (const auto* group = model->find(name)) {
                fields(*group, {});
                check(group->size() >= 2 && group->size() <= 33, "invalid tap count");
                taps->clear();
                for (std::size_t i = 1; i < group->size(); ++i) {
                    const auto* tap = group->find("Tap_" + std::to_string(i-1));
                    check(tap, "missing or unsupported tap");
                    const double value = parameter(*tap);
                    check(std::abs(value) <= 2 && (taps == &s.ffe || value >= 0), "invalid AMI tap");
                    taps->push_back(value);
                }
            }
        }
        if (auto* z = model->find("CTLE_Zero_Hz")) s.ctle_zero_hz = parameter(*z);
        if (auto* p = model->find("CTLE_Pole_Hz")) s.ctle_pole_hz = parameter(*p);
        check(s.ctle_zero_hz >= 0 && s.ctle_pole_hz >= 0, "invalid CTLE frequency");
    }
    return root;
}

// Exact zero-order-hold samples of the continuous-time shelf. Its step is
// 1 + (wp/wz - 1) exp(-wp*t). No allocations or IO in the Init kernel.
void init_filter(const Trace& h, const Trace& taps, unsigned stride, double boost,
                 double decay, double* out, std::size_t count) {
    double low = 0;
    for (std::size_t i = 0; i < count; ++i) {
        double x = 0;
        for (std::size_t j = 0; j < taps.size() && j*stride <= i; ++j)
            if (i-j*stride < h.size()) x += taps[j]*h[i-j*stride];
        out[i] = x + (boost-1)*(x-low);
        low += (1-decay)*(x-low);
    }
}

#ifdef __linux__
// Only the compiled reference kernel runs here. Shared output is prefilled
// with NaNs so short writes cannot masquerade as a valid, zero-padded trace.
void restricted_init(const Trace& h, const Trace& taps, unsigned stride, double boost,
                     double decay, Trace& out) {
    const auto bytes = out.size()*sizeof(double);
    auto* data = static_cast<double*>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                                          MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    check(data != MAP_FAILED, "cannot allocate worker output");
    std::fill_n(data, out.size(), std::numeric_limits<double>::quiet_NaN());
    const auto child = fork();
    if (!child) {
        sock_filter rules[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_exit_group, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS)
        };
        sock_fprog program{4, rules};
        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
            prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program)) _exit(1);
        init_filter(h, taps, stride, boost, decay, data, out.size());
        // Runtime exit hooks may access the signal stack after lockdown.
        syscall(SYS_exit_group, 0);
        __builtin_unreachable();
    }
    int status = 0;
    pid_t done = -1;
    if (child > 0) {
        do { done = waitpid(child, &status, 0); } while (done < 0 && errno == EINTR);
    }
    std::copy_n(data, out.size(), out.begin());
    munmap(data, bytes);
    check(done > 0 && WIFEXITED(status) && !WEXITSTATUS(status), "isolated Init failed");
}
#endif

Trace equalize(const Trace& h, const SerdesSettings& s, double dt, double amplitude) {
    const auto m = s.samples_per_ui;
    const double boost = s.ctle_zero_hz ? s.ctle_pole_hz/s.ctle_zero_hz : 1;
    const double exponent = 2*pi*s.ctle_pole_hz*dt;
    const double decay = std::exp(-exponent);
    const auto tail = exponent ? static_cast<std::size_t>(std::ceil(32/exponent)) : 0;
    Trace filtered(h.size() + m*(s.ffe.size()-1) + tail);
    if (s.isolated_init) {
#ifdef __linux__
        restricted_init(h, s.ffe, m, boost, decay, filtered);
        Trace replay(filtered.size());
        restricted_init(h, s.ffe, m, boost, decay, replay);
        check(filtered == replay, "short or nonrepeatable Init output");
#else
        throw std::invalid_argument("SerDes: isolated Init unavailable");
#endif
    } else {
        init_filter(h, s.ffe, m, boost, decay, filtered.data(), filtered.size());
    }
    for (auto& x : filtered) x *= amplitude;
    return pulse(filtered, m);
}
}  // namespace

SNode IbisAmiEngine::parse(std::string_view ami) {
    SerdesSettings settings;
    return apply_ami(ami, settings);
}

namespace {
unsigned levels(const SerdesSettings& s) {
    return s.modulation == SerdesModulation::nrz ? 2 : 4;
}

void validate(const SerdesSettings& s, const SerdesChannel& c) {
    const auto m = s.samples_per_ui;
    check((s.modulation == SerdesModulation::nrz || s.modulation == SerdesModulation::pam4) &&
          (s.pattern == SerdesPattern::prbs7 || s.pattern == SerdesPattern::prbs15),
          "unsupported modulation or PRBS");
    check(m >= 4 && m <= 256 && m <= c.impulse().size()/2 && s.phase.value_or(0) < m &&
          s.symbols >= 127 && s.symbols <= 2097152/m, "invalid sample count or phase");
    check(!s.ffe.empty() && s.ffe.size() <= 32 && s.main_tap < s.ffe.size() &&
          s.ffe[s.main_tap] > 0 && s.dfe_limits.size() <= 32, "invalid equalizer shape");
    for (double tap : s.ffe) check(std::abs(tap) <= 2, "invalid FFE tap");
    for (double limit : s.dfe_limits) check(limit >= 0 && limit <= 2, "invalid DFE limit");
    check(s.baud >= 0 && s.baud <= 1e15 && s.tx_rise_s >= 0 && s.tx_rise_s <= 1 &&
          (!s.rx_bandwidth_hz || s.rx_bandwidth_hz >= 1e-6) && s.rx_bandwidth_hz <= 1e18 &&
          s.noise_density_v2_per_ghz >= 0 && s.noise_density_v2_per_ghz <= 1 &&
          s.ctle_dc_db <= 0 && s.ctle_dc_db >= -60 && (!s.ctle_second_pole_hz || s.ctle_second_pole_hz >= 1e-6) &&
          s.ctle_second_pole_hz <= 1e18, "invalid reference filter");
    const double pole = s.ctle_pole_hz*c.sample_interval_s();
    check((!s.ctle_zero_hz && !s.ctle_pole_hz) ||
          (pole >= 0.0001 && pole <= 0.5 && s.ctle_zero_hz > 0 &&
           s.ctle_zero_hz <= s.ctle_pole_hz && s.ctle_pole_hz <= 100*s.ctle_zero_hz),
          "invalid CTLE shelf");
    check(s.tx_peak_v > 0 && s.tx_peak_v <= 10 && s.next_peak_v >= 0 && s.next_peak_v <= 10 &&
          s.fext_peak_v >= 0 && s.fext_peak_v <= 10 && s.rx_noise_rms_v >= 0 &&
          s.rx_noise_rms_v <= 10 && s.tx_snr_db >= 0 && s.tx_snr_db <= 400, "invalid amplitude");
    check(s.rj_rms_ui >= 0 && s.rj_rms_ui <= 0.5 && s.dj_pp_ui >= 0 && s.dj_pp_ui <= 1 &&
          s.dcd_pp_ui >= 0 && s.dcd_pp_ui <= 1, "invalid jitter");
    check(s.level_mismatch > 0 && s.level_mismatch <= 1 && s.detector_error_ratio >= 1e-18 &&
          s.detector_error_ratio < 0.5 && std::isfinite(s.required_com_db), "invalid COM settings");
    check(s.mask_half_height_v >= 0 && s.mask_half_height_v <= 10 && s.mask_half_width_ui >= 0 &&
          s.mask_half_width_ui <= 0.5, "invalid mask");
}

double sample(const Trace& v, double t) {
    const auto i = static_cast<std::ptrdiff_t>(std::floor(t));
    auto at = [&](auto k) { return k >= 0 && static_cast<std::size_t>(k) < v.size() ? v[k] : 0.; };
    return std::lerp(at(i), at(i+1), t-static_cast<double>(i));
}

double alphabet(unsigned index, unsigned count) {
    return 2.*index/(count-1)-1;
}

struct Path {
    Trace v;
    int start{};
};

int peak(const Trace& v) {
    return static_cast<int>(std::max_element(v.begin(), v.end(), [](double a, double b) {
        return std::abs(a) < std::abs(b);
    }) - v.begin());
}

// Worst-energy asynchronous alignment for each independent crosstalk source.
int aggressor_phase(const Trace& v, unsigned m) {
    Trace energy(m);
    for (std::size_t i = 0; i < v.size(); ++i) energy[i%m] += v[i]*v[i];
    return peak(energy);
}

Trace train(const Path& path, const SerdesSettings& s, unsigned phase) {
    Trace dfe;
    const auto t = path.start + static_cast<int>(phase);
    for (double bound : s.dfe_limits) {
        const double limit = bound*std::abs(sample(path.v, t));
        const auto offset = static_cast<int>((dfe.size()+1)*s.samples_per_ui);
        dfe.push_back(std::clamp(sample(path.v, t+offset), -limit, limit));
    }
    return dfe;
}

struct Cursor {
    double main{}, isi{}, jitter_squares{};
    Trace terms;
};

// Sample both pre- and post-cursors. DFE coefficients remain fixed for the
// complete sweep once clock recovery and training have finished.
Cursor cursor(const Path& path, const Trace& dfe, int stride, double phase) {
    Cursor c;
    const double center = path.start + phase;
    const int first = std::min(0, static_cast<int>(std::floor((-1-center)/stride)));
    const int last = std::max(static_cast<int>(dfe.size()),
        static_cast<int>(std::ceil((static_cast<double>(path.v.size())-center)/stride)));
    for (int i = first; i <= last; ++i) {
        const double t = center + i*stride;
        const double slope = (sample(path.v, t+1)-sample(path.v, t-1))*0.5*stride;
        c.jitter_squares += slope*slope;
        double x = sample(path.v, t);
        if (!i) {
            c.main = x;
            continue;
        }
        if (i > 0 && i <= static_cast<int>(dfe.size())) x -= dfe[i-1];
        c.isi += std::abs(x);
        if (std::abs(x) > 1e-14) c.terms.push_back(std::abs(x));
    }
    return c;
}

Trace offsets(const SerdesSettings& s) {
    Trace out{0};
    for (double pp : {s.dj_pp_ui, s.dcd_pp_ui}) {
        if (!pp) continue;
        const auto n = out.size();
        for (std::size_t i = 0; i < n; ++i) {
            out.push_back(out[i] + 0.5*pp*s.samples_per_ui);
            out[i] -= 0.5*pp*s.samples_per_ui;
        }
    }
    return out;
}

double gap(const Trace& lower, const Trace& upper) {
    double width = std::numeric_limits<double>::max();
    for (std::size_t i = 1; i < lower.size(); ++i)
        width = std::min(width, lower[i]-upper[i-1]);
    return width;
}

struct Envelope {
    Trace lower, upper;
    explicit Envelope(unsigned l) : lower(l, std::numeric_limits<double>::max()),
                                    upper(l, std::numeric_limits<double>::lowest()) {}

    void include(const Cursor& c, double xtalk) {
        for (unsigned k = 0; k < lower.size(); ++k) {
            const double mean = c.main*alphabet(k, static_cast<unsigned>(lower.size()));
            lower[k] = std::min(lower[k], mean-c.isi-xtalk);
            upper[k] = std::max(upper[k], mean+c.isi+xtalk);
        }
    }
};

unsigned recover(const Path& path, const SerdesSettings& s) {
    if (s.phase) return *s.phase;
    Trace gaps;
    for (unsigned p = 0; p < s.samples_per_ui; ++p) {
        Envelope bounds(levels(s));
        const auto dfe = train(path,s,p);
        for (double delta : offsets(s))
            bounds.include(cursor(path,dfe,static_cast<int>(s.samples_per_ui),p+delta),0);
        gaps.push_back(gap(bounds.lower,bounds.upper));
    }
    const auto best = *std::max_element(gaps.begin(), gaps.end());
    // Resolve a flat maximum at the middle of the longest optimum run.
    unsigned run = 0, longest = 0, phase = 0;
    for (unsigned p = 0; p < gaps.size(); ++p) {
        run = gaps[p] >= best-1e-12 ? run+1 : 0;
        if (run > longest) { longest = run; phase = p-(run-1)/2; }
    }
    return phase;
}

// Convolve independent, equiprobable symbol alphabets on a symmetric voltage
// grid. Sub-bin terms contribute their variance to the Gaussian component.
// Keeping the tail as erfc avoids cancellation even at very small DER.
struct Distribution {
    double step{}, sigma{}, shift{};
    Trace probability{1};

    Distribution(Trace terms, unsigned l, double noise, double offset) : shift(offset) {
        std::sort(terms.begin(), terms.end(), std::greater<>());
        step = std::max(1e-16, std::accumulate(terms.begin(), terms.end(), 0.)/8192);
        double variance = noise*noise;
        for (double tap : terms) {
            const int radius = static_cast<int>(std::round(tap/(step*(l-1))))*static_cast<int>(l-1);
            if (!radius) {
                variance += tap*tap*(l+1)/(3.*(l-1));
                continue;
            }
            Trace next(probability.size()+2*radius);
            for (unsigned k = 0; k < l; ++k) {
                const auto delta = static_cast<unsigned>(2*radius)*k/(l-1);
                for (std::size_t i = 0; i < probability.size(); ++i)
                    next[i+delta] += probability[i]/l;
            }
            probability.swap(next);
        }
        sigma = std::sqrt(variance);
    }

    double tail(double voltage) const {
        double sum = 0;
        for (std::size_t i = 0; i < probability.size(); ++i) {
            if (!probability[i]) continue;
            const double x = voltage - shift - step*(static_cast<double>(i) -
                                                      static_cast<double>(probability.size()-1)*0.5);
            if (sigma > 0) sum += probability[i]*0.5*std::erfc(x/(std::numbers::sqrt2*sigma));
            else if (x <= 0) sum += probability[i]*(x == 0 ? 0.5 : 1);
        }
        return sum;
    }
};

struct Mixture {
    std::vector<Distribution> components;
    double tail(double voltage) const {
        double total = 0;
        for (const auto& d : components) total += d.tail(voltage);
        return total/static_cast<double>(components.size());
    }

    double quantile(double der) const {
        double lo = 0, hi = 0;
        for (const auto& d : components)
            hi = std::max(hi, std::abs(d.shift) + d.step*static_cast<double>(d.probability.size()) +
                               12*d.sigma);
        for (int i = 0; i < 60; ++i) {
            const double mid = (lo+hi)/2;
            if (tail(mid) > der) lo = mid;
            else hi = mid;
        }
        return hi;
    }
};

void finish_eye(SerdesEye& eye, unsigned phase) {
    eye.height_v = std::max(0., eye.opening_v[phase]);
    auto first = phase, last = phase;
    if (eye.height_v > 0) {
        while (first && eye.opening_v[first-1] > 0) --first;
        while (last+1 < eye.opening_v.size() && eye.opening_v[last+1] > 0) ++last;
        eye.width_ui = static_cast<double>(last-first+1)/static_cast<double>(eye.opening_v.size());
    }
}

unsigned gray(unsigned k) { return k ^ (k >> 1); }

// Each slicer boundary changes the Hamming distance from the transmitted
// symbol. Sum those increments in both directions, including skipped levels.
double bit_error(const Distribution& d, double main, double nominal, unsigned l) {
    if (l == 2) return d.tail(main);
    double total = 0;
    for (unsigned sent = 0; sent < l; ++sent) {
        const double mean = main*alphabet(sent,l);
        for (unsigned k = 1; k < l; ++k) {
            const double threshold = nominal*(2.*k-l)/(l-1);
            const int change = std::popcount(gray(sent)^gray(k)) -
                               std::popcount(gray(sent)^gray(k-1));
            if (sent < k) total += change*d.tail(threshold-mean);
            else total -= change*d.tail(mean-threshold);
        }
    }
    return std::clamp(total/8,0.,1.);
}

// Convolve the sampled bathtub in time. A slip outside this UI samples
// independent data. Integrate the normal between half-sample boundaries.
Trace smear(const Trace& ber, double rms_ui) {
    if (!rms_ui) return ber;
    const double sigma = rms_ui*static_cast<double>(ber.size());
    auto q = [sigma](double x) { return 0.5*std::erfc(x/(std::numbers::sqrt2*sigma)); };
    Trace out(ber.size());
    for (std::size_t p = 0; p < ber.size(); ++p) {
        out[p] = 0.5*(q(static_cast<double>(p)+0.5)+q(static_cast<double>(ber.size()-p)-0.5));
        for (std::size_t i = 0; i < ber.size(); ++i) {
            const auto distance = static_cast<double>(std::max(i,p)-std::min(i,p));
            out[p] += ber[i]*(q(distance-0.5)-q(distance+0.5));
        }
    }
    return out;
}

void statistical(const std::vector<Path>& paths, const SerdesSettings& s, ComResult& result, bool score_only) {
    const auto& victim = paths.front();
    auto& eye = result.eye;
    const int m = static_cast<int>(s.samples_per_ui);
    const auto l = levels(s);
    const double symbol_variance = (l+1)/(3.*(l-1));
    eye.phase = recover(victim, s);
    eye.dfe_v = train(victim, s, eye.phase);
    const auto center = cursor(victim, eye.dfe_v, m, eye.phase);
    eye.peak_isi_v = center.isi;
    result.signal_v = s.level_mismatch*std::max(0., center.main)/(l-1);
    eye.jitter_rms_v = s.rj_rms_ui*std::sqrt(symbol_variance*center.jitter_squares);
    const double tx_noise = std::abs(center.main)*std::sqrt(symbol_variance)*std::pow(10., -s.tx_snr_db/20);
    eye.noise_rms_v = std::hypot(s.rx_noise_rms_v, tx_noise);
    Trace xtalk;
    for (std::size_t k = 1; k < paths.size(); ++k) {
        const auto c = cursor(paths[k], {}, m, 0);
        xtalk.push_back(std::abs(c.main));
        xtalk.insert(xtalk.end(), c.terms.begin(), c.terms.end());
    }
    const double peak_xtalk = std::accumulate(xtalk.begin(), xtalk.end(), 0.);
    const auto phases = offsets(s);
    for (unsigned p = 0; p < s.samples_per_ui; ++p) {
        if (score_only && p != eye.phase) continue;
        Envelope bounds(l);
        Mixture interference;
        double ber = 0;
        for (double delta : phases) {
            auto c = cursor(victim, eye.dfe_v, m, p+delta);
            bounds.include(c,peak_xtalk);
            c.terms.insert(c.terms.end(), xtalk.begin(), xtalk.end());
            Distribution d(std::move(c.terms), l, eye.noise_rms_v, 0);
            if (!score_only) ber += bit_error(d,c.main,center.main,l);
            if (p == eye.phase) {
                // Annex 93A projects random timing noise into voltage via
                // the local pulse slopes. The bathtub uses time convolution.
                const double rj = s.rj_rms_ui*std::sqrt(symbol_variance*c.jitter_squares);
                d.sigma = std::hypot(d.sigma,rj);
                d.shift = center.main-c.main;
                interference.components.push_back(std::move(d));
            }
        }
        eye.statistical.lower_v.push_back(bounds.lower);
        eye.statistical.upper_v.push_back(bounds.upper);
        eye.statistical.opening_v.push_back(gap(bounds.lower,bounds.upper));
        eye.statistical.ber.push_back(ber/static_cast<double>(phases.size()));
        if (p == eye.phase) result.interference_v = interference.quantile(s.detector_error_ratio);
    }
    if (!score_only) {
        eye.statistical.ber = smear(eye.statistical.ber,s.rj_rms_ui);
        finish_eye(eye.statistical, eye.phase);
    }
    result.com_db = db(result.signal_v) - db(result.interference_v);
    result.pass = result.signal_v > 0 && result.com_db >= s.required_com_db;
}

// x^7+x^6+1 and x^15+x^14+1, all-ones seed, MSB first. Consecutive
// Gray-coded bit pairs select PAM4 levels. Generate one cyclic history so
// that precursor and startup symbols have the same statistics as the run.
std::vector<unsigned> pattern(const SerdesSettings& s) {
    const unsigned order = s.pattern == SerdesPattern::prbs7 ? 7 : 15;
    const unsigned mask = (1u << order)-1;
    unsigned state = mask;
    auto bit = [&]() {
        const unsigned b = state >> (order-1);
        state = ((state << 1) | (b ^ ((state >> (order-2)) & 1))) & mask;
        return b;
    };
    std::vector<unsigned> indices(mask);
    for (auto& k : indices) {
        k = bit();
        if (levels(s) == 4) k = 2*k + bit();
        k ^= k >> 1;
    }
    return indices;
}

struct Noise {
    std::uint32_t state = 651;
    double uniform() {
        state = 1664525u*state + 1013904223u;
        return (static_cast<double>(state)+0.5)/4294967296.;
    }
    double normal() {
        const auto radius = std::sqrt(-2*std::log(uniform()));
        return radius*std::cos(2*pi*uniform());
    }
};

// Overlap-add a cyclic PRBS stimulus. Use the frequency domain for long
// records to bound the work independently of the channel's delay spread.
void add_waveform(Trace& wave, const Path& path, const std::vector<unsigned>& indices,
                  unsigned lane, unsigned padding, const SerdesSettings& s) {
    const int m = static_cast<int>(s.samples_per_ui);
    const int shift = static_cast<int>(padding) - path.start;
    const int period = static_cast<int>(indices.size());
    const int first = -(static_cast<int>(path.v.size()) + std::abs(shift))/m-1;
    const int last = (static_cast<int>(wave.size()) + std::abs(shift))/m+1;
    const auto source = [&](int i) {
        int k = (i + static_cast<int>(lane)*113) % period;
        if (k < 0) k += period;
        return alphabet(indices[k], levels(s));
    };
    std::vector<std::pair<int,double>> weights;
    for (std::size_t j = 0; j < path.v.size(); ++j)
        if (std::abs(path.v[j]) > 1e-14) weights.emplace_back(static_cast<int>(j), path.v[j]);
    if (weights.size()*static_cast<std::size_t>(last-first) < 20000000) {
        for (int i = first; i <= last; ++i) {
            const double x = source(i);
            for (const auto& [j, w] : weights) {
                const int t = i*m + shift + j;
                if (t >= 0 && t < static_cast<int>(wave.size())) wave[t] += x*w;
            }
        }
    } else {
        const auto n = std::bit_ceil(static_cast<std::size_t>((last-first)*m)+path.v.size());
        Spectrum drive(n), filter(n);
        for (int i = first; i <= last; ++i) drive[(i-first)*m] = source(i);
        std::copy(path.v.begin(), path.v.end(), filter.begin());
        fft(drive, -1);
        fft(filter, -1);
        for (std::size_t j = 0; j < n; ++j) drive[j] *= filter[j];
        fft(drive, 1);
        const auto begin = static_cast<std::size_t>(-first*m-shift);
        for (std::size_t j = 0; j < wave.size(); ++j)
            wave[j] += drive[begin+j].real()/static_cast<double>(n);
    }
}

void verify_bits(const std::vector<Path>& paths, const SerdesSettings& s, SerdesResult& eye) {
    const auto m = s.samples_per_ui, l = levels(s);
    const auto indices = pattern(s);
    const double main = sample(eye.pulse_v, paths.front().start + static_cast<int>(eye.phase));
    const unsigned padding = 5*m;
    Trace wave(m*s.symbols+2*padding);
    for (unsigned k = 0; k < paths.size(); ++k) {
        auto path = paths[k];
        if (k) path.start -= static_cast<int>(eye.phase);
        add_waveform(wave, path, indices, k, padding, s);
    }
    eye.bits = s.symbols*(l == 2 ? 1 : 2);
    eye.waveform_v.resize(m*s.symbols);
    eye.clock_s.resize(s.symbols);
    eye.measured.ber.resize(m);
    std::vector<Trace> lower(m, Trace(l, std::numeric_limits<double>::max()));
    std::vector<Trace> upper(m, Trace(l, std::numeric_limits<double>::lowest()));
    std::vector<Trace> history(m, Trace(eye.dfe_v.size()));
    for (auto& h : history)
        for (std::size_t j = 0; j < h.size(); ++j)
            h[j] = alphabet(indices[indices.size()-1-j], l);
    Noise noise;
    for (unsigned i = 0; i < s.symbols; ++i) {
        const unsigned sent = indices[i%indices.size()];
        const double jitter = s.rj_rms_ui*noise.normal() + (i%2 ? 0.5 : -0.5)*s.dcd_pp_ui +
                              (i%4 < 2 ? 0.5 : -0.5)*s.dj_pp_ui;
        eye.clock_s[i] = eye.ui_s*(i + jitter +
            (static_cast<double>(paths.front().start)+eye.phase)/m);
        for (unsigned p = 0; p < m; ++p) {
            const auto t = i*m+p;
            auto& h = history[p];
            const double v = sample(wave, padding+t+jitter*m) + eye.noise_rms_v*noise.normal() -
                             std::inner_product(h.begin(), h.end(), eye.dfe_v.begin(), 0.);
            eye.waveform_v[t] = v;
            lower[p][sent] = std::min(lower[p][sent], v);
            upper[p][sent] = std::max(upper[p][sent], v);
            unsigned decision = 0;
            bool hit = false;
            for (unsigned k = 1; k < l; ++k) {
                const double threshold = main*(2.*k-l)/(l-1);
                if (v >= threshold) ++decision;
                if (std::abs(static_cast<double>(p)-eye.phase) <= s.mask_half_width_ui*m &&
                    std::abs(v-threshold) < s.mask_half_height_v) hit = true;
            }
            if (hit) ++eye.mask_hits;
            const auto errors = std::popcount(gray(sent)^gray(decision));
            if (p == eye.phase) eye.errors += errors;
            eye.measured.ber[p] += errors;
            if (!h.empty()) {
                std::move_backward(h.begin(), h.end()-1, h.end());
                h[0] = alphabet(decision, l);
            }
        }
    }
    for (unsigned p = 0; p < m; ++p) {
        eye.measured.opening_v.push_back(gap(lower[p],upper[p]));
        eye.measured.ber[p] /= static_cast<double>(eye.bits);
    }
    eye.measured.lower_v = std::move(lower);
    eye.measured.upper_v = std::move(upper);
    finish_eye(eye.measured, eye.phase);
    if (!eye.errors) eye.zero_error_upper_95 = -std::expm1(std::log(0.05)/static_cast<double>(eye.bits));
}

// Reference transfer functions at the supplied package reference planes.
// Tr is the Gaussian 20-80% transition time. Integrate the one-sided input
// noise density through the receiver only, before applying transmitter loss.
struct Reference {
    double dt, receiver_noise;
    std::size_t bins;
    Spectrum transfer;

    Reference(const SerdesChannel& channel, const SerdesSettings& s)
        : dt(channel.sample_interval_s()), receiver_noise(s.rx_noise_rms_v),
          bins(channel.frequencies().size()) {
        if (!s.baud && !s.tx_rise_s && !s.rx_bandwidth_hz && !s.ctle_dc_db &&
            !s.ctle_second_pole_hz && !s.noise_density_v2_per_ghz) return;
        const double df = channel.frequencies()[1].hz;
        if (s.baud) {
            const double half = s.baud*s.samples_per_ui/(2*df);
            check(half >= static_cast<double>(bins-1) && half <= 262144 &&
                  std::abs(std::round(half)-half) < 1e-6, "baud grid must cover sweep and resolve df");
            bins = static_cast<std::size_t>(std::round(half))+1;
            dt = 1/(s.baud*s.samples_per_ui);
        }
        double area = 0;
        for (const auto& p : channel.frequencies()) {
            const Complex jf{0,p.hz};
            Complex rx = std::pow(10., s.ctle_dc_db/20);
            if (s.ctle_zero_hz)
                rx *= (1.+jf/s.ctle_zero_hz)/(1.+jf/s.ctle_pole_hz);
            if (s.ctle_second_pole_hz) rx /= 1.+jf/s.ctle_second_pole_hz;
            if (s.rx_bandwidth_hz) {
                const auto x = jf/s.rx_bandwidth_hz;
                rx /= 1.+x*(2.61312592975275+x*(3.414213562373095+x*(2.61312592975275+x)));
            }
            const bool endpoint = !p.hz || p.hz == channel.frequencies().back().hz;
            area += std::norm(rx)*(endpoint ? 0.5 : 1);
            const double tr = pi*p.hz*s.tx_rise_s/1.6832;
            transfer.push_back(rx*std::exp(-2*tr*tr));
        }
        receiver_noise = std::hypot(receiver_noise, std::sqrt(area*df*1e-9*s.noise_density_v2_per_ghz));
    }

    Trace filter(const SerdesChannel& c, const Trace& original, auto pick) const {
        if (transfer.empty()) return original;
        Spectrum h(bins);
        for (std::size_t i = 0; i < transfer.size(); ++i)
            h[i] = pick(c.frequencies()[i])*transfer[i];
        return inverse(std::move(h));
    }
};

ComResult run(const SerdesChannel& c, const auto& coupling, SerdesSettings& s, bool score_only = false) {
    if (!s.ami.empty()) apply_ami(s.ami, s);
    validate(s,c);
    const Reference reference(c,s);
    auto effective = s;
    effective.rx_noise_rms_v = reference.receiver_noise;
    if (!reference.transfer.empty()) effective.ctle_zero_hz = effective.ctle_pole_hz = 0;
    const auto h = reference.filter(c,c.impulse(),[](const auto& f) { return f.sdd21; });
    const int start = peak(h) + static_cast<int>(s.main_tap*s.samples_per_ui);
    std::vector<Path> paths;
    paths.push_back({equalize(h, effective, reference.dt, s.tx_peak_v), start});
    std::size_t next = 0, fext = 0;
    for (const auto& path : coupling) {
        const bool near = path.end == CrosstalkEnd::near_end;
        const auto index = near ? next++ : fext++;
        const auto impulse = reference.filter(c,path.impulse,[&](const auto& f) {
            return near ? f.next[index] : f.fext[index];
        });
        auto v = equalize(impulse, effective, reference.dt, near ? s.next_peak_v : s.fext_peak_v);
        const int phase = aggressor_phase(v, s.samples_per_ui);
        paths.push_back({std::move(v), phase});
    }
    ComResult result;
    result.eye.pulse_v = paths.front().v;
    result.eye.ui_s = reference.dt*s.samples_per_ui;
    statistical(paths, effective, result, score_only);
    if (!score_only) verify_bits(paths, s, result.eye);
    return result;
}

std::string array(const Trace& v) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << '[';
    for (std::size_t i = 0; i < v.size(); ++i) out << (i ? "," : "") << v[i];
    return out.str()+"]";
}

void write_equalizer(std::ostream& out, const SerdesEqualizer& e) {
    out << "\"ffe\":" << array(e.ffe) << ",\"main_tap\":" << e.main_tap
        << ",\"ctle_zero_hz\":" << e.ctle_zero_hz << ",\"ctle_pole_hz\":" << e.ctle_pole_hz
        << ",\"ctle_dc_db\":" << e.ctle_dc_db << ",\"ctle_second_pole_hz\":" << e.ctle_second_pole_hz;
}

void write_eye(std::ostream& out, const SerdesEye& eye) {
    out << "{\"height_v\":" << eye.height_v << ",\"width_ui\":" << eye.width_ui
        << ",\"opening_v\":" << array(eye.opening_v) << ",\"ber\":" << array(eye.ber)
        << ",\"bounds_v\":[";
    for (std::size_t i = 0; i < eye.lower_v.size(); ++i)
        out << (i ? ",[" : "[") << array(eye.lower_v[i]) << ',' << array(eye.upper_v[i]) << ']';
    out << "]}";
}
}  // namespace

std::optional<SerdesClockReplay> IbisAmiEngine::replay_clock(
        const RecoveryConfig& c, std::span<const DataTransition> edges) {
    auto eye = replay_eye(c, edges);
    if (!eye) return {};
    SerdesClockReplay out{};
    out.eye = std::move(*eye);
    const auto origin = edges.front();
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    for (std::size_t i = 0; i < out.eye.phase_error_s.size(); ++i) {
        // The first edge sets the phase. Both references skip acquisition.
        const auto j = i + out.eye.excluded + 1;
        const auto edge = edges[j];
        if (edge.bit - edges[j - 1].bit > 1) ++out.gaps;
        const double elapsed = (edge.time_s - origin.time_s) * c.bit_rate_hz;
        // A double loses half-cycle resolution at 2^52 cycles.
        if (elapsed >= 0x1p52 || edge.bit - origin.bit >= (std::uint64_t{1} << 52))
            return {};
        const double offset = elapsed - static_cast<double>(edge.bit - origin.bit);
        low = std::min(low, offset);
        high = std::max(high, offset);
        out.peak_error_s = std::max(out.peak_error_s, std::abs(out.eye.phase_error_s[i]));

        // Even an ideal oscillator can correct at most this many cycles.
        // The linear loop can follow a steady offset outside its capture range.
        const double excess = std::abs(offset) - c.capture_fraction * elapsed;
        const double slips = std::round(std::max(0., excess));
        out.minimum_slips = std::max(out.minimum_slips, static_cast<std::uint64_t>(slips));
    }
    out.nominal_pp_ui = high - low;
    out.nominal_eye_ui = std::max(0., 1 - out.nominal_pp_ui);
    return out;
}

SerdesResult IbisAmiEngine::simulate(const SerdesChannel& c, const SerdesSettings& settings) {
    auto s = settings;
    return run(c, c.coupling_, s).eye;
}

ComResult ComAnalyzer::analyze(const SerdesChannel& c, const SerdesSettings& settings) {
    auto s = settings;
    auto result = run(c, c.coupling_, s);
    const auto& eye = result.eye;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(17)
        << R"({"schema":"serdes-com-1","method":"IEEE 802.3 Annex 93A","provenance":"reference-model",)"
        << R"("scope":"screening only, supplied reference planes, no silicon or protocol signoff",)"
        << R"("warning":"Statistical BER is extrapolated. Zero-error bound assumes independent trials.",)"
        << "\"channel\":{\"sha256\":\"" << c.digest_ << "\",\"z0_ohm\":" << c.z0_
        << ",\"extrapolated_dc\":" << c.extrapolated_ << ",\"negative_energy_fraction\":" << c.negative_
        << ",\"negative_energy_limit\":" << c.tolerance_ << ",\"pairs\":[";
    for (std::size_t i = 0; i < c.pairs_.size(); ++i)
        out << (i ? ",[" : "[") << c.pairs_[i].positive << ',' << c.pairs_[i].negative << ']';
    out << "],\"aggressors\":[";
    for (std::size_t i = 0; i < c.coupling_.size(); ++i) {
        const auto& path = c.coupling_[i];
        if (i) out << ',';
        out << "{\"end\":\"" << (path.end == CrosstalkEnd::near_end ? "NEXT" : "FEXT")
            << "\",\"sha256\":\"" << path.digest << "\"}";
    }
    out << R"(],"frequency_columns":["hz","insertion_loss_db","return_loss_db","ild_db","icr_db"],"frequency_data":[)";
    for (std::size_t i = 0; i < c.frequencies_.size(); ++i) {
        const auto& f = c.frequencies_[i];
        out << (i ? ",[" : "[") << f.hz << ',' << f.insertion_loss_db << ','
            << f.return_loss_db << ',' << f.ild_db << ',';
        if (f.icr_db) out << *f.icr_db;
        else out << "null";
        out << ']';
    }
    out << "]},\"parameters\":{\"mode\":\"" << (s.isolated_init ? "isolated-init" : "builtin")
        << "\",\"reset\":true,\"ami_sha256\":\"" << input_sha256(s.ami) << "\",\"levels\":" << levels(s)
        << ",\"ui_s\":" << eye.ui_s << ",\"sample_interval_s\":" << eye.ui_s/s.samples_per_ui
        << ",\"baud\":" << 1/eye.ui_s << ",\"tx_rise_s\":" << s.tx_rise_s
        << ",\"rx_bandwidth_hz\":" << s.rx_bandwidth_hz
        << ",\"noise_density_v2_per_ghz\":" << s.noise_density_v2_per_ghz
        << ",\"samples_per_ui\":" << s.samples_per_ui << ",\"symbols\":" << s.symbols
        << ",\"pattern\":\"" << (s.pattern == SerdesPattern::prbs7 ? "PRBS7" : "PRBS15")
        << "\",\"noise_seed\":651,\"tx_peak_v\":" << s.tx_peak_v << ',';
    write_equalizer(out,s);
    out << ",\"dfe_limits\":" << array(s.dfe_limits)
        << ",\"cdr\":" << !s.phase << ",\"phase\":" << eye.phase << ",\"dfe_v\":" << array(eye.dfe_v)
        << ",\"rj_rms_ui\":" << s.rj_rms_ui << ",\"dj_pp_ui\":" << s.dj_pp_ui
        << ",\"dcd_pp_ui\":" << s.dcd_pp_ui << ",\"rx_noise_rms_v\":" << s.rx_noise_rms_v
        << ",\"tx_snr_db\":" << s.tx_snr_db << ",\"next_peak_v\":" << s.next_peak_v
        << ",\"fext_peak_v\":" << s.fext_peak_v << ",\"level_mismatch\":" << s.level_mismatch
        << ",\"detector_error_ratio\":" << s.detector_error_ratio << ",\"required_com_db\":" << s.required_com_db
        << ",\"mask_half_width_ui\":" << s.mask_half_width_ui << ",\"mask_half_height_v\":" << s.mask_half_height_v
        << "},\"com\":{\"signal_v\":" << result.signal_v << ",\"interference_v\":" << result.interference_v
        << ",\"db\":" << result.com_db << ",\"pass\":" << result.pass
        << "},\"peak_isi_v\":" << eye.peak_isi_v << ",\"noise_rms_v\":" << eye.noise_rms_v
        << ",\"jitter_rms_v\":" << eye.jitter_rms_v << ",\"statistical\":";
    write_eye(out, eye.statistical);
    out << ",\"measured\":";
    write_eye(out, eye.measured);
    out << ",\"bits\":" << eye.bits << ",\"errors\":" << eye.errors << ",\"mask_hits\":" << eye.mask_hits
        << ",\"zero_error_upper_95\":";
    if (eye.zero_error_upper_95) out << *eye.zero_error_upper_95;
    else out << "null";
    result.json = out.str()+"}";
    return result;
}

ComResult ComAnalyzer::optimize(const SerdesChannel& c, const SerdesSettings& settings,
                                const std::vector<SerdesEqualizer>& candidates) {
    check(settings.ami.empty() && !candidates.empty() && candidates.size() <= 4096,
          "expected a bounded reference equalizer search without AMI overrides");
    std::ostringstream trials;
    trials.imbue(std::locale::classic());
    trials << std::setprecision(17);
    std::size_t best = 0;
    double score = std::numeric_limits<double>::lowest();
    auto s = settings;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        static_cast<SerdesEqualizer&>(s) = candidates[i];
        const auto trial = run(c,c.coupling_,s,true);
        trials << (i ? ",{" : "{");
        write_equalizer(trials,s);
        trials << ",\"com_db\":" << trial.com_db << '}';
        if (trial.signal_v > 0 && trial.com_db > score) {
            best = i;
            score = trial.com_db;
        }
    }
    static_cast<SerdesEqualizer&>(s) = candidates[best];
    auto result = analyze(c,s);
    result.chosen_equalizer = best;
    result.json.pop_back();
    result.json += ",\"chosen_equalizer\":" + std::to_string(best) +
                   ",\"trials\":[" + trials.str() + "]}";
    return result;
}

std::string SerdesResult::svg() const {
    const auto m = statistical.ber.size();
    check(m >= 2 && phase < m && waveform_v.size() >= 2*m &&
          statistical.lower_v.size() == m && statistical.upper_v.size() == m, "missing eye samples");
    double range = std::max(1e-12, std::abs(waveform_v[peak(waveform_v)]));
    for (const auto* bounds : {&statistical.lower_v, &statistical.upper_v}) {
        for (const auto& row : *bounds) {
            check(row.size() == statistical.lower_v.front().size(), "incomplete eye bounds");
            for (double v : row) range = std::max(range,std::abs(v));
        }
    }
    auto x = [m](std::size_t p) { return 72+320.*static_cast<double>(p)/static_cast<double>(m); };
    auto y = [range](double v) { return 160-100*v/range; };
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(3)
        << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 744 492">)"
        << R"(<title>Reference eye and modelled BER bathtub</title>)"
        << R"(<rect width="744" height="492" fill="white"/>)"
        << R"(<g font-family="sans-serif" font-size="12" fill="#26394d">)"
        << R"(<text x="72" y="28" font-size="16">PRBS eye (V)</text>)"
        << R"(<text x="480" y="28" fill="#344bb2">Statistical bounds</text>)"
        << R"(<text x="612" y="28" fill="#884416">Sample phase</text>)"
        << R"(<text x="72" y="302" font-size="16">Modelled BER</text>)"
        << R"(<path stroke="#d8e1e9" d="M72 60H712M72 160H712M72 260H712M72 326H712M72 386H712M72 446H712M392 46V270M392 320V446"/>)"
        << R"(<g text-anchor="end"><text x="65" y="64">)" << range
        << R"(</text><text x="65" y="164">0</text><text x="65" y="264">)" << -range
        << R"(</text><text x="65" y="330">1</text><text x="65" y="390">1e-9</text>)"
        << R"(<text x="65" y="450">&lt;=1e-18</text></g>)"
        << R"(<text x="72" y="472">0 UI</text><text x="380" y="472">1 UI</text>)"
        << R"(<text x="686" y="472">2 UI</text></g>)";
    // Each trace spans two adjacent symbols, including the crossing.
    for (std::size_t i = 0; i+2*m <= waveform_v.size() && i < 128*m; i += m) {
        out << R"(<path stroke="#006d77" opacity=".14" fill="none" d=")";
        for (std::size_t j = 0; j < 2*m; ++j)
            out << (j ? 'L' : 'M') << x(j) << ' ' << y(waveform_v[i+j]);
        out << R"("/>)";
    }
    for (std::size_t start : {std::size_t{0},m}) {
        for (const auto* bounds : {&statistical.lower_v, &statistical.upper_v}) {
            for (std::size_t k = 0; k < bounds->front().size(); ++k) {
                out << R"(<path stroke="#344bb2" stroke-dasharray="4 3" fill="none" d=")";
                for (std::size_t j = 0; j < m; ++j)
                    out << (j ? 'L' : 'M') << x(start+j) << ' ' << y((*bounds)[j][k]);
                out << R"("/>)";
            }
        }
        out << R"(<path stroke="#006d77" stroke-width="2" fill="none" d=")";
        for (std::size_t j = 0; j < m; ++j) {
            const double decades = -std::log10(std::max(1e-18,statistical.ber[j]));
            out << (j ? 'L' : 'M') << x(start+j) << ' ' << 326+120*decades/18;
        }
        out << R"("/><path stroke="#884416" d="M)" << x(start+phase) << " 46V270M"
            << x(start+phase) << R"( 320V446"/>)";
    }
    return out.str()+"</svg>";
}

}  // namespace kr
