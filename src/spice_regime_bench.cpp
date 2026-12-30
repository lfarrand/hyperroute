// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_regime_bench.hpp"
#include "kr/external_spice_adapter.hpp"
#include "page_alloc.hpp"
#include "spice_regime_checks.hpp"
#include "spice_regime_fixtures.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr::regime {
namespace {
namespace fs = std::filesystem;
constexpr double min_fill = 3.5;

void check(bool ok, std::string_view reason) {
    if (!ok) throw std::runtime_error(std::string(reason));
}

std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    return out;
}

std::string read_local(const fs::path& path, std::size_t limit) {
    check(fs::is_regular_file(fs::symlink_status(path)), "Expected a local regular file");
    const auto size = fs::file_size(path);
    check(size && size <= limit, "Invalid local file size");
    std::ifstream in(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    check(in.read(bytes.data(), static_cast<std::streamsize>(size)) && in.peek() == EOF && !in.bad(),
          "Incomplete local read");
    return bytes;
}

void manifest(const fs::path& path, auto run) {
    std::istringstream rows(read_local(path, 65536));
    for (std::string line; std::getline(rows, line);) {
        std::istringstream fields(line);
        fields.imbue(std::locale::classic());
        std::string license, digest, name, extra;
        check((fields >> license >> digest >> name) && !(fields >> extra) &&
              (license == "BSD-3-Clause" || license == "Apache-2.0") &&
              name.front() != '.' && name.find_first_not_of(
                  "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == std::string::npos,
              "Expected license, SHA-256 and a sibling deck filename");
        auto deck = read_local(path.parent_path()/name, 32*1024*1024);
        check(input_sha256(deck) == digest, "Local SPICE digest mismatch");
        run(Fixture{"local", "tran", std::move(deck)}, license);
    }
}

void loads(std::ostream& out, const Fixture& f, PreparedSpice& prepared) {
    out << R"(,"load_sweep":{"reports":[)";
    const auto offset = f.deck.find(" 5\n");
    for (int ohms : {2, 10, 5}) {
        const SpiceParameter change{"Rload", static_cast<double>(ohms)};
        const auto trial = prepared.run(std::span(&change, 1));
        auto fresh = f.deck;
        fresh.replace(offset+1, 1, std::to_string(ohms));
        const auto reference = simulate_spice(fresh);
        check(trial.passed && trial.json == reference.json && trial.html == reference.html,
              "PDN load sweep differs from fresh solve");
        out << (ohms == 2 ? "" : ",") << std::quoted(input_sha256(trial.json));
    }
    const auto& counts = prepared.counts();
    check(counts.preparations == 1 && counts.plans == 1 && counts.solves == 4 && counts.fallback.empty(),
          "PDN sweep reparsed or fell back");
    out << R"(],"preparations":)" << counts.preparations << R"(,"solves":)" << counts.solves << '}';
}
}  // namespace

TransientComparison compare_records(const TransientRecord& a, const TransientRecord& b,
                                    const std::vector<TransientWindow>& windows) {
    TransientLimits limits{{TransientDifference::solver}, .001, .005, windows};
    if (a.engine != b.engine) {
        limits.permitted.insert(TransientDifference::engine);
        limits.permitted.insert(TransientDifference::version);
    }
    auto comparison = transient_equivalence_check(a, b, limits);
    check(comparison.verdict == "pass", "Transient parity: " + comparison.first_mismatch);
    return comparison;
}

double sweep_peak(const SpiceResult& a, const SpiceResult& b) {
    check(a.passed && b.passed && !a.axis.empty() && a.axis.size() == b.axis.size() &&
          !a.probes.empty() && a.probes.size() == b.probes.size(), "Missing SPICE results");
    double peak = 0;
    for (std::size_t p = 0; p < a.probes.size(); ++p) {
        const auto& x = a.probes[p];
        const auto& y = b.probes[p];
        check(x.node == y.node && x.samples.size() == a.axis.size() && y.samples.size() == a.axis.size(),
              "Different SPICE probes");
        for (std::size_t i = 0; i < a.axis.size(); ++i) {
            check(std::abs(a.axis[i]-b.axis[i]) <= 1e-12*std::max(1., std::abs(a.axis[i])),
                  "Different SPICE grids");
            const double delta = std::abs(x.samples[i]-y.samples[i]);
            check(std::isfinite(delta) && delta <= 1e-9 + 1e-6*std::abs(x.samples[i]), "SPICE probe mismatch");
            peak = std::max(peak, delta);
        }
    }
    return peak;
}

void verify_job(std::string_view name, std::string_view mode, const detail::SparseJob& job) {
    const auto& ref = job.reference;
    const auto& s = job.candidate;
    const auto& d = s.decision;
    check(ref.wave.passed && !ref.wave.probes.empty() && ref.portable.solves &&
          ref.portable.worst <= 1 && s.worst <= 1, "Failed SPICE assertion or residual");
    check(s.probes && d.n == ref.rows && d.nnz && (mode == "tran") == ref.record.has_value(),
          "Missing structural probe or wrong analysis");
    if (d.candidate()) {
        const bool available = spice_accelerate_support() != AccelerateSupport::unavailable;
        check(d.elements && (available ? job.fallback == "none" && s.verified == ref.rhs_count :
                                         job.fallback == "unavailable"), "Failed Accelerate trial");
    } else {
        check(job.fallback == d.reason && !s.analyses && !s.factorizations && !s.solves,
              "Bypassed structural fallback");
    }
    const auto fill = static_cast<double>(d.elements.value_or(0))/static_cast<double>(d.nnz);
    if (name == "tiny")
        check(d.reason == "below_min_n" && d.n < 1000 && !s.estimates, "Tiny gate");
    if (name == "pex") check(d.candidate() && fill >= 10, "PEX fill gate");
    if (name == "pdn")
        check(d.reason == (mode == "op" ? "below_min_reuse" : "below_min_fill"), "PDN gate");
    // With only adjacent pairs, the maximum is one diagonal and one
    // ground entry per node, both directions per link and ground itself.
    if (name == "active")
        check(d.reason == "below_min_fill" && d.elements && fill < min_fill && d.nnz == 4*d.n-5,
              "Active fill gate or disconnected chain");
}

namespace {
// Fix the event definitions before either engine runs. Allow one native
// mesh time step of skew. A gap over 0.51 ns is inconclusive and fails.
std::vector<TransientWindow> events(const Fixture& f) {
    if (f.mode != "tran" || f.name == "local") return {};
    const double threshold = f.name == "pdn" ? .993 : f.name == "active" ? .025 : .01;
    return {{f.name == "tiny" ? "out" : "n0", 0, 1.6e-8, threshold, 2.5e-10, 5e-10, 5.1e-10}};
}

void compare_engine(std::ostream& out, const Fixture& f, SpiceOptions options,
                    const detail::CircuitTrial& ref, const std::string& engine) {
    options.engine = engine;
    const auto run = detail::isolated_reference(f.deck, options);
    out << ",\"" << engine << R"(":{"version":)" << std::quoted(run.version)
        << R"(,"points":)" << run.wave.axis.size();
    if (ref.record) {
        const auto result = compare_records(*ref.record, run.record.value(), events(f));
        out << R"(,"comparison":)" << result.json;
    } else {
        out << R"(,"peak_v":)" << sweep_peak(ref.wave, run.wave);
    }
    out << R"(,"verdict":"pass"})";
}

void verify(const Fixture& f, std::string_view license, const SpiceRegimeOptions& config,
            std::ostream& out, std::ostream& local) {
    SpiceOptions options;
    if (!f.schematic.components.empty()) options.schematic = &f.schematic;
    options.pex = f.pex;
    SparseGate gate;
    gate.min_fill = min_fill;
    // The AC grid changes coefficients at every frequency. Exercise
    // its fill gate independently of the repeated-RHS heuristic.
    if (f.mode == "ac") gate.min_reuse = 0;
    const auto job = detail::compare_sparse_job(f.deck, detail::SparsePolicy::structure, gate, options, events(f));
    verify_job(f.name, f.mode, job);
    const auto& ref = job.reference;
    const auto label = f.name + "_" + f.mode;
    out << R"({"case":)" << std::quoted(label) << R"(,"deck_sha256":)" << std::quoted(input_sha256(f.deck))
        << R"(,"max_scaled_residual":)" << ref.portable.worst << R"(,"dispatch":)" << job.digest;
    if (f.name == "active") out << R"(,"non_ground_btf_blocks":1)";
    if (!license.empty()) out << R"(,"license":)" << std::quoted(license);
    if (f.mode == "tran" && f.reduction.transient_checked)
        out << R"(,"ticer":{"eliminated":)" << f.reduction.nodes_eliminated
            << R"(,"peak_v":)" << f.reduction.transient_peak_v
            << R"(,"limit_v":)" << f.reduction.transient_limit_v << '}';

    // The ordinary native path has no supernodal dispatch. Its prepared
    // stamp plan runs with the requested workers, including every RHS.
    {
        PreparedSpice prepared(f.deck, options, config.threads);
        TransientRecord record;
        const auto native = prepared.run({}, ref.record ? &record : nullptr);
        check(native.passed && prepared.counts().fallback.empty(), "Native trial failed");
        out << R"(,"native_sha256":)" << std::quoted(input_sha256(native.json));
        if (ref.record) {
            const auto result = compare_records(*ref.record, record, events(f));
            out << R"(,"transient":)" << result.json;
        } else {
            out << R"(,"native_peak_v":)" << sweep_peak(ref.wave, native);
        }
        if (f.name == "pdn" && f.mode == "op") loads(out, f, prepared);
    }
    if (config.ngspice) compare_engine(out, f, options, ref, "ngspice");
    if (config.xyce) compare_engine(out, f, options, ref, "xyce");
    out << '}';
    local << R"({"case":)" << std::quoted(label) << R"(,"phases":)" << job.timings
          << R"(,"process_peak_rss_bytes":)";
    if (const auto peak = detail::process_peak_working_set_bytes()) local << *peak;
    else local << "null";
    local << '}';
}
}  // namespace
}  // namespace kr::regime

namespace kr {
SpiceRegimeReport spice_regime_bench(const SpiceRegimeOptions& options) {
    using namespace regime;
    const bool full = options.pdn_nodes != 0;
    check(!full || (options.pdn_nodes >= 10000 && options.pdn_nodes <= 250000), "Invalid PDN size");
    auto out = stream(), local = stream();
    out << R"({"schema":1,"cases":[)";
    local << R"({"scope":"non-exclusive local diagnostics","cases":[)";
    bool first = true;
    auto run = [&](const Fixture& f, std::string_view license = {}) {
        if (!first) {
            out << ',';
            local << ',';
        }
        first = false;
        try {
            verify(f, license, options, out, local);
        } catch (const std::exception& e) {
            throw std::runtime_error(f.name + " ." + f.mode + ": " + e.what());
        }
    };
    if (!options.manifest.empty()) manifest(options.manifest, run);
    run(tiny());
    auto pex = mesh(full, options.ticer);
    run(pex);
    pex.mode = "ac";
    pex.deck.replace(pex.deck.rfind(".tran"), std::string::npos, ".ac lin 3 1k 1meg\n");
    run(pex);
    {
        auto rail = pdn(full ? options.pdn_nodes : 1026);
        run(rail);
        rail.mode = "tran";
        rail.deck.replace(rail.deck.rfind(".op"), std::string::npos, transient);
        run(rail);
    }
    run(active(full));
    return {out.str() + "]}", local.str() + "]}"};
}
}  // namespace kr
