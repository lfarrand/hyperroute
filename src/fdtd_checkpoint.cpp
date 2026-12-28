// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_checkpoint.hpp"

#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Index = std::array<std::size_t, 3>;
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;
constexpr std::array names{"Ex", "Ey", "Ez", "Hx", "Hy", "Hz", "Kx", "Ky"};

void check(bool condition, const char* message) {
    if (!condition) throw std::invalid_argument(message);
}

std::ostringstream text_stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

// Fixed-width little-endian words. No object padding, pointers or locale.
void append(std::string& bytes, std::uint64_t word) {
    for (int i = 0; i < 8; ++i) {
        bytes.push_back(static_cast<char>(word & 255));
        word >>= 8;
    }
}

struct Key {
    std::string bytes;
    void add(double v) { append(bytes, std::bit_cast<std::uint64_t>(v)); }
    void add(const std::string& s) { append(bytes, s.size()); bytes += s; }
    void add(Vec2 p) { put(p.x, p.y); }
    void add(Box b) { put(b.x0, b.y0, b.x1, b.y1); }
    void add(const Shape& s) { put(s.kind, s.a, s.b, s.r, s.pts, s.holes); }
    void add(const FieldCell& c) { put(c.x, c.y, c.z, c.conductor, c.vertical); }
    void add(FdtdSite s) { put(s.x, s.y, s.z, s.component); }
    void add(FdtdSeed s) { put(s.site, s.value); }
    void add(const FdtdProbeRegion& r) { put(r.first, r.last, r.quantity, r.hz); }
    template<class T> void add(const T& v) { append(bytes, static_cast<std::uint64_t>(v)); }
    template<class T> void add(const std::optional<T>& v) {
        add(v.has_value());
        if (v) add(*v);
    }
    template<class T> void add(const std::vector<T>& v) {
        append(bytes, v.size());
        for (const auto& x : v) add(x);
    }
    template<class T, std::size_t N> void add(const std::array<T, N>& v) {
        for (const auto& x : v) add(x);
    }
    template<class... T> void put(const T&... args) { (add(args), ...); }
};

void identify(const FieldMesh& m, const FdtdExperiment& e, FdtdRecord& r) {
    Key materials;
    materials.add(m.layers.size());
    for (const auto& l : m.layers)
        materials.put(l.name, l.source, l.top, l.bottom, l.epsilon_r, l.loss_tangent);
    materials.add(m.bodies.size());
    for (const auto& b : m.bodies)
        materials.put(b.reference, b.material_source, b.bounds, b.top, b.bottom, b.epsilon_r);
    r.material_sha256 = input_sha256(materials.bytes);

    Key input;
    input.put(e.board_revision, m.refill_source, m.crop, m.review_crop, m.contact, m.contact_z,
              m.ports, m.feed_nets, m.omissions, m.substitutions, m.conductors, m.outlines, m.cutouts,
              m.x, m.y, m.z, m.copper, m.terminals);
    const auto& q = e.request;
    input.put(q.steps, q.step_limit, q.check_every, q.workers, q.dt, q.cpml, q.magnetic_symmetry,
              q.initial, q.probes, q.decay_fraction, q.energy_limit_j, e.to_board.offset,
              e.to_board.rot_deg, e.to_board.mirror_x, e.regions, e.port.has_value());
    if (e.port) {
        const auto& p = *e.port;
        input.put(p.signal.conductor, p.signal.z, p.ground.conductor, p.ground.z, p.direction,
                  p.plane, p.strips, p.z0, p.load.ohms, p.load.henry, p.load.farad,
                  p.band.low_hz, p.band.high_hz, p.band.model, p.frequencies_hz, p.pulse_sigma_hz);
    }
    r.input_sha256 = input_sha256(input.bytes);
}

constexpr std::string_view schema = "HRFDTD01";
constexpr std::size_t digest_size = 64;

struct Archive final : detail::FdtdArchive {
    std::string bytes;
    std::size_t cursor = 0, limit;
    bool reading;

    Archive(const FdtdCheckpoint& file, const FdtdRecord& record, bool port, bool load)
        : limit(file.max_bytes), reading(load) {
        const std::string header = std::string(schema) + (port ? 'P' : 'C') +
                                   record.input_sha256 + record.material_sha256;
        if (!reading) {
            bytes = header;
            return;
        }
        std::ifstream in(file.file, std::ios::binary | std::ios::ate);
        const auto length = static_cast<std::streamoff>(in.tellg());
        check(length >= 0 && static_cast<std::uintmax_t>(length) <= limit, "Cannot read checkpoint or size limit exceeded");
        bytes.resize(static_cast<std::size_t>(length));
        in.seekg(0);
        check(in.read(bytes.data(), length) && in.peek() == EOF, "Incomplete checkpoint read");
        check(bytes.starts_with(schema), "Unsupported FDTD checkpoint version");
        check(bytes.size() >= header.size() + digest_size && bytes[schema.size()] == header[schema.size()],
              "Incomplete or unsupported FDTD capture");
        check(bytes.starts_with(header), "Changed FDTD inputs or materials");
        const auto end = bytes.size() - digest_size;
        check(input_sha256(std::string_view(bytes).substr(0, end)) == bytes.substr(end), "Corrupt checkpoint");
        bytes.resize(end);
        cursor = header.size();
    }

    std::uint64_t word(std::uint64_t v) {
        if (!reading) {
            check(bytes.size() <= limit && limit - bytes.size() >= 8 + digest_size, "Checkpoint size limit");
            append(bytes, v);
            return v;
        }
        check(bytes.size() - cursor >= 8, "Partial checkpoint state");
        v = 0;
        for (int i = 0; i < 8; ++i)
            v |= std::uint64_t(static_cast<unsigned char>(bytes[cursor++])) << (8 * i);
        return v;
    }

    void index(std::size_t& v) override {
        const auto n = word(v);
        check(n <= std::numeric_limits<std::size_t>::max(), "Checkpoint index overflow");
        v = static_cast<std::size_t>(n);
    }

    void value(double& v) override {
        v = std::bit_cast<double>(word(std::bit_cast<std::uint64_t>(v)));
        check(std::isfinite(v), "Non-finite FDTD checkpoint");
    }

    void transfer(FdtdResult& run, const detail::FdtdHistory& history, FdtdRecord& record,
                  const FdtdExperiment& e) {
        const auto& q = e.request;
        const auto end = std::min(q.steps, q.step_limit);
        const auto interval = e.port ? 1 : q.check_every;
        index(run.steps);
        check(run.steps <= end && run.steps < std::numeric_limits<std::size_t>::max(), "Invalid checkpoint step");
        const auto energy_count = run.steps / interval + 1 + (run.steps == end && run.steps % interval);
        if (reading) {
            check(energy_count <= (bytes.size() - cursor) / 8, "Missing energy samples");
            run.energy.resize(energy_count);
        }
        for (std::size_t i = 0; i < energy_count; ++i) {
            auto& sample = run.energy.at(i);
            sample.step = i > run.steps / interval ? end : i * interval;
            value(sample.joules);
        }
        // Reconstruct the stop flags from the same energy samples as Grid::sample.
        const auto last = run.energy.back();
        const bool checked = last.step == run.steps;
        if (checked && q.energy_limit_j && last.joules > q.energy_limit_j) run.stop = FdtdStop::energy_limit;
        else if (checked && q.decay_fraction && run.energy.front().joules > 0 &&
                 last.joules <= q.decay_fraction * run.energy.front().joules) run.stop = FdtdStop::decay;
        else if (run.steps == q.steps) run.stop = FdtdStop::duration;
        else run.stop = FdtdStop::step_limit;
        run.converged = run.stop == FdtdStop::decay;
        run.complete = run.converged || run.stop == FdtdStop::duration;
        record.cancelled = run.stop == FdtdStop::step_limit && run.steps < end;
        check(run.steps || run.stop == FdtdStop::energy_limit, "Empty checkpoint");

        for (auto& trace : run.traces) {
            if (reading) {
                check(run.steps + 1 <= (bytes.size() - cursor) / 8, "Missing probe samples");
                trace.resize(run.steps + 1);
            }
            for (auto& v : trace) value(v);
        }
        for (auto& field : run.fields)
            for (auto& v : field) value(v);
        history(*this);
        for (auto& view : record.views)
            for (auto& sample : view.readings) complex(sample.phasor);
        if (reading) check(cursor == bytes.size(), "Trailing checkpoint state");
    }

    void commit(const std::filesystem::path& path) {
        bytes += input_sha256(bytes);
        std::string error;
        if (!write_file_atomic(path, bytes, &error)) throw std::runtime_error(error);
    }
};

FdtdPosition local(const Transform& t, FdtdPosition p) {
    const auto xy = rotate(Vec2{p[0], p[1]} - t.offset, -t.rot_deg);
    return {t.mirror_x ? -xy.x : xy.x, xy.y, p[2]};
}

std::size_t nearest(const std::vector<double>& axis, double p, bool centred) {
    check(std::isfinite(p) && p >= axis.front() - kZeroGap && p <= axis.back() + kZeroGap,
          "Probe outside mesh");
    std::size_t best = 0;
    double distance = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i + centred < axis.size(); ++i) {
        const auto d = std::abs(p - (centred ? std::midpoint(axis[i], axis[i + 1]) : axis[i]));
        if (d < distance) {
            best = i;
            distance = d;
        }
    }
    return best;
}

struct Sampler {
    std::size_t offset, row, plane, nz;
    FdtdView view;

    Sampler(const FieldMesh& m, const Transform& t, const FdtdProbeRegion& region,
            const std::set<Index>& sheets, std::size_t& budget)
        : offset(0), row(m.x.size()), plane(row * m.y.size()), nz(m.z.size()),
          view{region.quantity, region.hz, {}, {}} {
        const auto c = static_cast<unsigned>(region.quantity);
        check(c < names.size() && region.hz > 0 && std::isfinite(region.hz), "Unsupported field capture");
        const auto a = local(t, region.first), b = local(t, region.last);
        const std::array axes{&m.x, &m.y, &m.z};
        Index start{};
        std::array<bool, 3> centred{};
        std::size_t count = 1;
        for (unsigned d = 0; d < 3; ++d) {
            const auto& axis = *axes[d];
            centred[d] = c >= 6 ? d != 2 : ((c % 3 == d) == (c < 3));
            start[d] = nearest(axis, std::min(a[d], b[d]), centred[d]);
            const auto last = nearest(axis, std::max(a[d], b[d]), centred[d]);
            view.dimensions[d] = last - start[d] + 1;
            check(view.dimensions[d] <= budget / count, "Probe volume exceeds size limit");
            count *= view.dimensions[d];
        }
        budget -= count;
        offset = start[0] + start[1] * row + start[2] * plane;
        const auto [nx, ny, depth] = view.dimensions;
        view.readings.reserve(count);
        for (std::size_t z = 0; z < depth; ++z)
            for (std::size_t y = 0; y < ny; ++y)
                for (std::size_t x = 0; x < nx; ++x) {
                    const Index cell{start[0] + x, start[1] + y, start[2] + z};
                    check(c < 6 || sheets.contains(cell), "Surface current requires copper");
                    FdtdPosition p{};
                    for (int d = 0; d < 3; ++d) {
                        const auto& axis = *axes[d];
                        const auto i = cell[d];
                        p[d] = centred[d] ? std::midpoint(axis[i], axis[i + 1]) : axis[i];
                    }
                    const auto xy = t.apply(Vec2{p[0], p[1]});
                    view.readings.push_back({{xy.x, xy.y, p[2]}, {}});
                }
    }

    void sample(const FdtdResult& r, FdtdView& output) const {
        const auto c = static_cast<unsigned>(output.quantity);
        const auto time = (r.steps - (c >= 3 ? 0.5 : 0.0)) * r.dt;
        const auto phase = std::polar(1.0, -turn * output.hz * time);
        const auto [nx, ny, depth] = output.dimensions;
        std::size_t i = 0;
        for (std::size_t z = 0; z < depth; ++z)
            for (std::size_t y = 0; y < ny; ++y)
                for (std::size_t x = 0; x < nx; ++x) {
                    const auto n = offset + x + row * y + plane * z;
                    // K = z cross (H_below - H_above). Average the two faces
                    // at the centre of the sheet. Outside the box H is zero.
                    const auto h = [&](std::size_t j) {
                        const auto d = c == 6 ? 4 : 3;
                        const auto stride = c == 6 ? row : 1;
                        return std::midpoint(r.fields[j][d], r.fields[j + stride][d]);
                    };
                    const auto jump = [&] {
                        return (n / plane + 1 < nz ? h(n) : 0) - (n >= plane ? h(n - plane) : 0);
                    };
                    const auto v = c < 6 ? r.fields[n][c] : c == 6 ? -jump() : jump();
                    output.readings[i++].phasor += v * phase;
                }
    }
};

}  // namespace

FdtdRecord run_fdtd_local(const FieldMesh& mesh, const FdtdExperiment& e, const FdtdCheckpoint& file) {
    check(file.action == FdtdAction::start || file.action == FdtdAction::resume ||
          file.action == FdtdAction::reopen, "Invalid checkpoint action");
    check(mesh.pass && mesh.x.size() >= 2 && mesh.y.size() >= 2 && mesh.z.size() >= 2, "Invalid field mesh");
    FdtdRecord record;
    identify(mesh, e, record);
    record.warnings = mesh.omissions;
    record.warnings.insert(record.warnings.end(), mesh.substitutions.begin(), mesh.substitutions.end());
    record.requested_steps = e.request.steps;

    std::set<Index> sheets;
    if (std::any_of(e.regions.begin(), e.regions.end(), [](auto& r) { return r.quantity >= FdtdQuantity::Kx; }))
        for (const auto& c : mesh.copper) sheets.insert({c.x, c.y, c.z});
    std::vector<Sampler> samplers;
    auto budget = file.max_bytes / sizeof(Complex);
    for (const auto& region : e.regions) {
        auto& sampler = samplers.emplace_back(mesh, e.to_board, region, sheets, budget);
        record.views.push_back(std::move(sampler.view));
    }

    detail::FdtdObserver observer;
    if (file.action != FdtdAction::start) {
        observer.restore = [&](FdtdResult& r, const detail::FdtdHistory& history) {
            Archive archive(file, record, e.port.has_value(), true);
            archive.transfer(r, history, record, e);
            if (file.action == FdtdAction::reopen) return false;
            check(record.cancelled, "Only interrupted calculations can resume");
            record.cancelled = false;
            return true;
        };
    }
    observer.sample = [&](const FdtdResult& r) {
        for (std::size_t i = 0; i < samplers.size(); ++i) {
            check(record.views[i].hz * r.dt < 0.5, "Probe exceeds the sampling limit");
            samplers[i].sample(r, record.views[i]);
        }
        record.cancelled = !r.complete && r.stop == FdtdStop::step_limit && r.steps < e.request.step_limit &&
                           file.cancel && file.cancel(r.steps);
        return !record.cancelled;
    };
    if (!file.file.empty() && file.action != FdtdAction::reopen) {
        observer.save = [&](FdtdResult& r, const detail::FdtdHistory& history) {
            Archive archive(file, record, e.port.has_value(), false);
            archive.transfer(r, history, record, e);
            archive.commit(file.file);
        };
    }
    if (e.port)
        record.reflection = detail::observe_port(mesh, e.request, *e.port, &observer, record.run);
    else
        record.run = detail::observe_cpu(mesh, e.request, nullptr, &observer);
    // Only normalise a display copy. Checkpoints always contain raw sums.
    if (record.run.steps)
        for (auto& view : record.views)
            for (auto& sample : view.readings) sample.phasor *= 2.0 / record.run.steps;
    return record;
}

std::string_view FdtdView::units() const {
    return quantity <= FdtdQuantity::Ez ? "V/m" : "A/m";
}

std::optional<std::size_t> FdtdView::peak() const {
    if (readings.empty()) return {};
    auto it = std::max_element(readings.begin(), readings.end(), [](const auto& a, const auto& b) {
        return std::abs(a.phasor) < std::abs(b.phasor);
    });
    return static_cast<std::size_t>(it - readings.begin());
}

std::size_t FdtdView::navigate(std::size_t cursor, char key) const {
    if (readings.empty()) return 0;
    check(cursor < readings.size(), "Invalid field cursor");
    if (key == 'p') return *peak();
    std::size_t stride = 1;
    for (int d = 0; d < 3; ++d) {
        const auto i = cursor / stride % dimensions[d];
        if (key == "hj["[d] && i) return cursor - stride;
        if (key == "lk]"[d] && i + 1 < dimensions[d]) return cursor + stride;
        stride *= dimensions[d];
    }
    return cursor;
}

std::string FdtdView::vtk() const {
    check(!readings.empty(), "Empty field volume");
    auto out = text_stream();
    const auto [nx, ny, nz] = dimensions;
    check(nx && ny && nz && readings.size() / nx / ny == nz && nx * ny * nz == readings.size(),
          "Invalid field volume");
    out << "# vtk DataFile Version 3.0\n" << names.at(static_cast<unsigned>(quantity)) << ' '
        << units() << " peak, " << hz << " Hz, board um, phase rad\nASCII\n";
    // Rectilinear when mesh and board axes agree. Explicit points preserve
    // arbitrary rotations, reflections and nonuniform spacing without resampling.
    const auto& origin = readings.front().board_um;
    if ((nx == 1 || (readings[1].board_um[1] == origin[1] && readings[1].board_um[0] > origin[0])) &&
        (ny == 1 || (readings[nx].board_um[0] == origin[0] && readings[nx].board_um[1] > origin[1]))) {
        out << "DATASET RECTILINEAR_GRID\nDIMENSIONS " << nx << ' ' << ny << ' ' << nz << '\n';
        std::size_t stride = 1;
        for (int d = 0; d < 3; ++d) {
            out << "XYZ"[d] << "_COORDINATES " << dimensions[d] << " double\n";
            for (std::size_t i = 0; i < dimensions[d]; ++i)
                out << readings[i * stride].board_um[d] << '\n';
            stride *= dimensions[d];
        }
    } else {
        out << "DATASET STRUCTURED_GRID\nDIMENSIONS " << nx << ' ' << ny << ' ' << nz
            << "\nPOINTS " << readings.size() << " double\n";
        for (const auto& p : readings)
            out << p.board_um[0] << ' ' << p.board_um[1] << ' ' << p.board_um[2] << '\n';
    }
    out << "POINT_DATA " << readings.size() << "\nSCALARS magnitude double\nLOOKUP_TABLE default\n";
    for (const auto& p : readings) out << std::abs(p.phasor) << '\n';
    out << "SCALARS phase_rad double\nLOOKUP_TABLE default\n";
    for (const auto& p : readings) out << std::arg(p.phasor) << '\n';
    return out.str();
}

std::string_view FdtdRecord::reason() const {
    if (cancelled) return "cancelled";
    constexpr std::array reasons{"duration", "step limit", "decay", "non-finite", "energy limit"};
    return reasons.at(static_cast<unsigned>(run.stop));
}

std::optional<Vec2> FdtdRecord::smith(std::size_t bin) const {
    if (!reflection || bin >= reflection->bins.size()) return {};
    const auto& b = reflection->bins[bin];
    if (b.state != FdtdBinState::valid || !b.s11) return {};
    return Vec2{b.s11->real(), b.s11->imag()};
}

std::string FdtdRecord::table() const {
    auto out = text_stream();
    out << "Steps " << run.steps << '/' << requested_steps << ' ' << reason() << '\n';
    for (const auto& warning : warnings) out << "Mesh warning: " << warning << '\n';
    out << "component Hz x_um y_um z_um linear_peak units phase_rad maximum\n";
    for (const auto& view : views) {
        const auto peak = view.peak();
        for (std::size_t i = 0; i < view.readings.size(); ++i) {
            const auto& p = view.readings[i];
            out << names.at(static_cast<unsigned>(view.quantity)) << ' ' << view.hz << ' '
                << p.board_um[0] << ' ' << p.board_um[1] << ' ' << p.board_um[2] << ' '
                << std::abs(p.phasor) << ' ' << view.units() << ' ' << std::arg(p.phasor)
                << ' ' << (peak == i ? "*" : "-") << '\n';
        }
    }
    if (reflection) {
        out << "Hz S11_real S11_imag\n";
        for (std::size_t i = 0; i < reflection->bins.size(); ++i)
            if (auto p = smith(i)) out << reflection->bins[i].hz << ' ' << p->x << ' ' << p->y << '\n';
    }
    return out.str();
}

}  // namespace kr
