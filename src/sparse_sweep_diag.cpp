// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sparse_sweep_diag.hpp"
#include "sparse_lu.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numeric>
#include <optional>
#include <sstream>
#include <type_traits>

namespace kr {
namespace {
using Indices = std::vector<std::size_t>;
using Vector = std::vector<double>;
constexpr std::array axes{"step", "frequency", "component"};
constexpr std::size_t reference_limit = 64;

std::ostringstream json() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

void array(std::ostream& out, std::span<const std::size_t> values) {
    out << '[';
    for (std::size_t i = 0; i < values.size(); ++i) out << (i ? "," : "") << values[i];
    out << ']';
}

// Maximum absolute real or imaginary component. No squares or sums of magnitudes.
std::optional<double> finite_norm(const auto& values) {
    double largest = 0;
    for (const auto v : values) {
        for (double x : {std::real(v), std::imag(v)}) {
            if (!std::isfinite(x)) return std::nullopt;
            largest = std::max(largest, std::abs(x));
        }
    }
    return largest;
}

void write_norm(std::ostream& out, std::optional<double> value) {
    if (value) out << *value;
    else out << "null";
}

template<class T>
double validate(SparseSweepSample<T>& s) {
    const auto n = s.rhs.size();
    if (!n || n > SpiceCsc<T>::max_rows || s.rows.size() > SpiceCsc<T>::max_entries ||
        s.offsets.size() != n+1 || s.offsets.front() || s.offsets.back() != s.rows.size() ||
        s.values.size() != s.rows.size() || (!s.solution.empty() && s.solution.size() != n) ||
        (!s.order.empty() && s.order.size() != n) || s.ideal_sources.size() > n ||
        s.ohms.size() > SpiceCsc<T>::max_entries || static_cast<std::size_t>(s.axis) >= axes.size())
        throw std::invalid_argument("Invalid sparse sweep dimensions or axis");
    for (std::size_t j = 0; j < n; ++j) {
        if (s.offsets[j+1] < s.offsets[j] || s.offsets[j+1] > s.rows.size())
            throw std::invalid_argument("Invalid sparse column offsets");
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p)
            if (s.rows[p] >= n || (p > s.offsets[j] && s.rows[p-1] >= s.rows[p]) || s.values[p] == T{})
                throw std::invalid_argument("Invalid sparse column entry");
    }
    if (!s.order.empty()) {
        Indices ids(s.order.begin(), s.order.end());
        std::sort(ids.begin(), ids.end());
        if (std::adjacent_find(ids.begin(), ids.end()) != ids.end())
            throw std::invalid_argument("Duplicate variable ID");
        if (ids.front() == 0 && ids.back() == ids.size()-1 &&
            std::equal(ids.begin(), ids.end(), s.order.begin())) s.order = {};
    }
    std::vector<bool> seen(n);
    for (auto row : s.ideal_sources) {
        if (row >= n || seen[row]) throw std::invalid_argument("Invalid ideal source row");
        seen[row] = true;
    }
    for (double r : s.ohms)
        if (!std::isfinite(r) || r <= 0) throw std::invalid_argument("Invalid resistance");
    const auto rhs_norm = finite_norm(s.rhs);
    if (!rhs_norm || !finite_norm(s.values) || !finite_norm(s.solution))
        throw std::invalid_argument("Nonfinite sparse sweep data");
    return *rhs_norm;
}

template<class T>
std::vector<T> residual(const SparseSweepSample<T>& s, const auto& x) {
    std::vector<T> r(s.rhs.begin(), s.rhs.end());
    for (std::size_t j = 0; j < r.size(); ++j)
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p) {
            const auto i = s.rows[p];
            r[s.transpose ? j : i] -= s.values[p]*x[s.transpose ? i : j];
        }
    return r;
}

struct Conversion {
    std::size_t rounded{}, flushed{}, overflow{};
    double smallest{}, largest{};

    double convert(double x) {
        const double a = std::abs(x);
        if (a == 0) return 0;
        if (smallest == 0 || a < smallest) smallest = a;
        largest = std::max(largest, a);
        if (a > std::numeric_limits<float>::max()) {
            ++overflow;
            return 0; // Exclude this conversion from the trial and row sum check.
        }
        const double y = static_cast<float>(x);
        if (y == 0) ++flushed;
        else if (x != y) ++rounded;
        return y;
    }

    void write(std::ostream& out) const {
        out << "{\"min_nonzero\":" << smallest << ",\"max\":" << largest
            << ",\"rounded\":" << rounded << ",\"to_zero\":" << flushed
            << ",\"out_of_range\":" << overflow << '}';
    }
};

// A nodal shunt can disappear even if no individual entry rounds to zero.
// Compare A*1 before and after conversion, with both sums evaluated in FP64.
template<class T>
bool scales(std::ostream& out, const SparseSweepSample<T>& s) {
    const auto n = s.rhs.size();
    std::vector<bool> diagonal(n);
    std::vector<T> original(n), rounded(n);
    Conversion a, b;
    for (std::size_t j = 0; j < n; ++j) {
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p) {
            const auto i = s.rows[p];
            if (i == j) diagonal[i] = true;
            original[i] += s.values[p];
            if constexpr (std::is_same_v<T, double>) rounded[i] += a.convert(s.values[p]);
            else rounded[i] += T{a.convert(s.values[p].real()), a.convert(s.values[p].imag())};
        }
        b.convert(std::real(s.rhs[j]));
        b.convert(std::imag(s.rhs[j]));
    }
    Indices zeros;
    std::size_t lost = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!diagonal[i]) zeros.push_back(i);
        if (original[i] != T{} && rounded[i] == T{}) ++lost;
    }
    out << ",\"zero_diagonal\":";
    array(out, zeros);
    out << ",\"ideal_sources\":";
    array(out, s.ideal_sources);
    out << ",\"sub_milliohm\":" << std::count_if(s.ohms.begin(), s.ohms.end(), [](double r) { return r < .001; })
        << ",\"min_ohms\":";
    if (s.ohms.empty()) out << "null";
    else out << *std::min_element(s.ohms.begin(), s.ohms.end());
    out << ",\"matrix_components\":";
    a.write(out);
    out << ",\"rhs_components\":";
    b.write(out);
    out << ",\"lost_row_sums\":";
    if (a.overflow) out << "null";
    else out << lost;
    return !a.overflow && !b.overflow;
}

// Augment the column-to-row matching, then pair the unmatched indices in
// ascending order to obtain a square permutation even for deficient patterns.
template<class T>
void blocks(std::ostream& out, const SparseSweepSample<T>& s) {
    const auto n = s.rhs.size();
    Indices column(n, n);
    std::vector<bool> visited(n);
    auto augment = [&](auto& self, std::size_t j) -> bool {
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p) {
            const auto i = s.rows[p];
            if (visited[i]) continue;
            visited[i] = true;
            if (column[i] == n || self(self, column[i])) {
                column[i] = j;
                return true;
            }
        }
        return false;
    };
    std::size_t rank = 0;
    for (std::size_t j = 0; j < n; ++j) {
        std::fill(visited.begin(), visited.end(), false);
        if (augment(augment, j)) ++rank;
    }
    for (std::size_t j = 0; j < n; ++j)
        if (std::find(column.begin(), column.end(), j) == column.end())
            *std::find(column.begin(), column.end(), n) = j;

    // Transitive closure on the small matched graph. A block reaches
    // strictly more vertices than any downstream block it depends on.
    std::vector<std::vector<bool>> reach(n, std::vector<bool>(n));
    for (std::size_t j = 0; j < n; ++j) {
        reach[j][j] = true;
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p) reach[column[s.rows[p]]][j] = true;
    }
    for (std::size_t k = 0; k < n; ++k)
        for (std::size_t i = 0; i < n; ++i)
            if (reach[i][k])
                for (std::size_t j = 0; j < n; ++j)
                    if (reach[k][j]) reach[i][j] = true;

    Indices order(n), rows, cols, sizes, block(n, n);
    std::iota(order.begin(), order.end(), 0);
    auto count = [&](auto j) { return std::count(reach[j].begin(), reach[j].end(), true); };
    std::stable_sort(order.begin(), order.end(), [&](auto i, auto j) { return count(i) > count(j); });
    for (auto i : order) {
        if (block[i] != n) continue;
        sizes.push_back(0);
        for (std::size_t j = 0; j < n; ++j) {
            if (!reach[i][j] || !reach[j][i]) continue;
            block[j] = sizes.size()-1;
            ++sizes.back();
            cols.push_back(j);
            rows.push_back(std::find(column.begin(), column.end(), j)-column.begin());
        }
    }
    std::size_t coupling = 0;
    for (std::size_t j = 0; j < n; ++j)
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p) {
            const auto from = block[column[s.rows[p]]];
            if (from > block[j]) throw std::logic_error("Invalid triangular permutation");
            if (from != block[j]) ++coupling;
        }
    out << ",\"btf\":{\"structural_rank\":" << rank << ",\"rows\":";
    array(out, rows);
    out << ",\"columns\":";
    array(out, cols);
    out << ",\"sizes\":";
    array(out, sizes);
    out << ",\"coupling_entries\":" << coupling << '}';
}

// Small offline reference only. Keep each precision's row permutation and
// fill independent of the sparse solver and of the structural matching.
template<class F>
struct Reference {
    std::vector<std::vector<F>> lu;
    Indices rows;
    std::size_t fill{};
    const char* status = "ok";

    explicit Reference(const SparseSweepSample<double>& s) {
        const auto n = s.rhs.size();
        lu.assign(n, std::vector<F>(n));
        rows.resize(n);
        std::iota(rows.begin(), rows.end(), 0);
        for (std::size_t j = 0; j < n; ++j)
            for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p) {
                const auto i = s.rows[p];
                lu[s.transpose ? j : i][s.transpose ? i : j] = static_cast<F>(s.values[p]);
            }
        const auto original = lu;
        for (std::size_t k = 0; k < n; ++k) {
            auto pivot = k;
            for (auto i = k+1; i < n; ++i)
                if (std::abs(lu[i][k]) > std::abs(lu[pivot][k])) pivot = i;
            if (lu[pivot][k] == 0) {
                status = "zero_pivot";
                rows.resize(k);
                return;
            }
            std::swap(rows[k], rows[pivot]);
            std::swap(lu[k], lu[pivot]);
            for (auto i = k+1; i < n; ++i) {
                lu[i][k] /= lu[k][k];
                for (auto j = k+1; j < n; ++j) {
                    lu[i][j] -= lu[i][k]*lu[k][j];
                    if (!std::isfinite(lu[i][j])) {
                        status = "overflow";
                        rows.resize(k+1);
                        return;
                    }
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j)
                if (lu[i][j] != 0 && original[rows[i]][j] == 0) ++fill;
    }

    void write(std::ostream& out) const {
        out << "{\"factor\":\"" << status << "\",\"pivots\":";
        array(out, rows);
        out << ",\"fill\":";
        if (rows.size() == lu.size()) out << fill;
        else out << "null";
        out << '}';
    }

    Vector solve(std::span<const double> b) const {
        const auto n = b.size();
        if (rows.size() != n) return {};
        std::vector<F> x(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (std::abs(b[rows[i]]) > std::numeric_limits<F>::max()) return {};
            x[i] = static_cast<F>(b[rows[i]]);
            for (std::size_t j = 0; j < i; ++j) x[i] -= lu[i][j]*x[j];
        }
        for (auto i = n; i-- > 0;) {
            for (auto j = i+1; j < n; ++j) x[i] -= lu[i][j]*x[j];
            x[i] /= lu[i][i];
            if (!std::isfinite(x[i])) return {};
        }
        if constexpr (std::is_same_v<F, double>) return x;
        Vector result(n);
        for (std::size_t i = 0; i < n; ++i) result[i] = x[i];
        return result;
    }
};

void precision(std::ostream& out, const SparseSweepSample<double>& s, bool convertible) {
    Reference<double> fp64(s);
    out << ",\"fp64\":";
    fp64.write(out);
    const auto reference = fp64.solve(s.rhs);
    if (reference.empty()) {
        out << ",\"reference_residual_inf\":null";
        return;
    }
    out << ",\"reference_residual_inf\":";
    write_norm(out, finite_norm(residual(s, reference)));
    const auto n = reference.size();
    Vector sums(n);
    for (std::size_t j = 0; j < n; ++j)
        for (auto p = s.offsets[j]; p < s.offsets[j+1]; ++p)
            sums[s.transpose ? j : s.rows[p]] += std::abs(s.values[p]);
    double scale = *std::max_element(sums.begin(), sums.end());
    sums.assign(n, 0);
    for (std::size_t j = 0; j < n; ++j) {
        Vector unit(n);
        unit[j] = 1;
        const auto column = fp64.solve(unit);
        if (column.empty()) {
            scale = std::numeric_limits<double>::infinity();
            break;
        }
        for (std::size_t i = 0; i < n; ++i) sums[i] += std::abs(column[i]);
    }
    const double condition = scale * *std::max_element(sums.begin(), sums.end());
    out << ",\"condition_inf_unscaled\":";
    if (std::isfinite(condition)) out << condition;
    else out << "null";
    if (!convertible) {
        out << ",\"fp32\":null";
        return;
    }
    Reference<float> fp32(s);
    out << ",\"fp32\":";
    fp32.write(out);
    if (fp32.rows.size() != n) return;

    Vector x(n), r(s.rhs.begin(), s.rhs.end());
    double previous = std::numeric_limits<double>::infinity();
    out << ",\"refinement\":[";
    const char* stop = "limit";
    for (int iteration = 0; iteration <= 4; ++iteration) {
        const auto update = fp32.solve(r);
        if (update.empty()) {
            stop = "out_of_range";
            break;
        }
        Vector error(n);
        for (std::size_t i = 0; i < n; ++i) {
            x[i] += update[i];
            error[i] = x[i]-reference[i];
        }
        r = residual(s, x);
        const auto current = finite_norm(r);
        const auto distance = finite_norm(error);
        out << (iteration ? "," : "") << "{\"residual_inf\":";
        write_norm(out, current);
        out << ",\"error_inf\":";
        write_norm(out, distance);
        out << '}';
        if (!current || !distance) {
            stop = "out_of_range";
            break;
        }
        if (*current == 0 || *current >= previous) {
            stop = *current == 0 ? "zero_residual" : "stalled";
            break;
        }
        previous = *current;
    }
    out << "],\"stop\":\"" << stop << '"';
}

// Merge the two sorted row lists within each column. A moved entry
// contributes one removal and one insertion even when nnz stays fixed.
template<class T>
void compare(std::ostream& out, const SparseSweepSample<T>& s, const auto& base, auto& history) {
    if (!base) {
        out << "null";
        return;
    }
    const auto n = s.rhs.size();
    const bool reordered = n != base->rhs.size() ||
        !std::equal(s.order.begin(), s.order.end(), base->order.begin(), base->order.end());
    const bool transposed = s.transpose != base->transpose;
    if (reordered || transposed) {
        out << "{\"order_changed\":" << reordered << ",\"transpose_changed\":" << transposed << '}';
        if (reordered) ++history.reordered;
        if (transposed) ++history.transposed;
        return;
    }

    std::size_t rhs = 0, added = 0, removed = 0, changed = 0;
    std::vector<bool> touched(n);
    Indices rows, cols;
    for (std::size_t j = 0; j < n; ++j) {
        if (s.rhs[j] != base->rhs[j]) ++rhs;
        auto p = s.offsets[j], q = base->offsets[j];
        while (p < s.offsets[j+1] || q < base->offsets[j+1]) {
            const auto i = p < s.offsets[j+1] ? s.rows[p] : n;
            const auto old = q < base->offsets[j+1] ? base->rows[q] : n;
            if (i < old) {
                ++added;
                ++p;
            } else if (old < i) {
                ++removed;
                ++q;
            } else if (s.values[p++] != base->values[q++]) {
                ++changed;
            } else {
                continue;
            }
            touched[std::min(i, old)] = true;
            if (cols.empty() || cols.back() != j) cols.push_back(j);
        }
    }
    for (std::size_t i = 0; i < n; ++i)
        if (touched[i]) rows.push_back(i);
    if (s.transpose) std::swap(rows, cols);
    const auto repeated = std::any_of(history.sets.begin(), history.sets.end(), [&](const auto& set) {
        return rows == set.first && cols == set.second;
    });
    ++history.rows[rows.size()];
    ++history.columns[cols.size()];
    ++history.rhs[rhs];
    if (added || removed) ++history.structure;
    if (repeated) ++history.repeats;
    out << "{\"order_changed\":false,\"rhs\":" << rhs << ",\"coefficients\":" << changed
        << ",\"added\":" << added << ",\"removed\":" << removed
        << ",\"rows\":" << rows.size() << ",\"columns\":" << cols.size()
        << ",\"repeated_set\":" << repeated
        << ",\"response_bytes\":" << std::uint64_t{sizeof(T)}*n*rows.size() << '}';
    if (!rows.empty()) {
        if (history.sets.size() == 8) history.sets.pop_front();
        history.sets.emplace_back(std::move(rows), std::move(cols));
    }
}

void histogram(std::ostream& out, const auto& bins) {
    out << '{';
    bool first = true;
    for (auto [count, samples] : bins) {
        out << (first ? "" : ",") << '"' << count << "\":" << samples;
        first = false;
    }
    out << '}';
}
}  // namespace

template<class T>
std::string SparseSweepDiagnostics<T>::observe(const SparseSweepSample<T>& sample) {
    auto s = sample;
    const double rhs_norm = validate(s);
    auto out = json();
    const auto axis = static_cast<std::size_t>(s.axis);
    out << "{\"axis\":\"" << axes[axis] << "\",\"n\":" << s.rhs.size()
        << ",\"nnz\":" << s.rows.size() << ",\"factorized\":" << s.factorized
        << ",\"complex\":" << !std::is_same_v<T, double> << ",\"transpose\":" << s.transpose
        << ",\"rhs_component_inf\":" << rhs_norm;
    if (!s.solution.empty()) {
        out << ",\"residual_component_inf\":";
        write_norm(out, finite_norm(residual(s, s.solution)));
    }
    const bool convertible = scales(out, s);
    if (s.rhs.size() <= reference_limit) {
        blocks(out, s);
        if constexpr (std::is_same_v<T, double>) precision(out, s, convertible);
    }
    auto next = std::make_shared<Snapshot>(Snapshot{
        {s.offsets.begin(), s.offsets.end()}, {s.rows.begin(), s.rows.end()}, {s.order.begin(), s.order.end()},
        {s.values.begin(), s.values.end()}, {s.rhs.begin(), s.rhs.end()}, s.transpose});
    // Sets from any axis refer to positions in the old equation order.
    if (last_ && (last_->order != next->order || last_->rhs.size() != next->rhs.size() ||
                  last_->transpose != next->transpose))
        for (auto& pair : histories_)
            for (auto& history : pair) history.sets.clear();
    out << ",\"previous\":";
    compare(out, s, last_, histories_[axis][0]);
    out << ",\"factor\":";
    compare(out, s, factor_, histories_[axis][1]);
    last_ = std::move(next);
    if (s.factorized) factor_ = last_;
    out << '}';
    return out.str();
}

template<class T>
std::string SparseSweepDiagnostics<T>::distribution() const {
    auto out = json();
    out << '{';
    for (std::size_t i = 0; i < axes.size(); ++i) {
        out << (i ? "," : "") << '"' << axes[i] << "\":{";
        for (std::size_t j = 0; j < 2; ++j) {
            const auto& h = histories_[i][j];
            out << (j ? ",\"factor\":" : "\"previous\":") << "{\"repeats\":" << h.repeats
                << ",\"reordered\":" << h.reordered << ",\"transposed\":" << h.transposed
                << ",\"structure\":" << h.structure << ",\"changed_rows\":";
            histogram(out, h.rows);
            out << ",\"changed_columns\":";
            histogram(out, h.columns);
            out << ",\"changed_rhs\":";
            histogram(out, h.rhs);
            out << '}';
        }
        out << '}';
    }
    out << '}';
    return out.str();
}

template class SparseSweepDiagnostics<double>;
template class SparseSweepDiagnostics<std::complex<double>>;
}  // namespace kr
