// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_routability.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>

#include "kr/board_input.hpp"

namespace kr::routability {
namespace {

constexpr int plane = side * side;
constexpr int channels = 7;
constexpr int dimensions = channels * 3;
using Features = std::array<double, dimensions>;
using Map = std::vector<Features>;
constexpr std::string_view schema =
    "kr.routability.1/8x8-y-up/layer,pins-rudy-blockage-escape-track-layers-area/"
    "self-cross-netmean/peak/12-stumps-or-6-softsign/open-overflow-new_drc";

double squash(double x) { return x / (1 + x); }
double square(double x) { return x * x; }

struct Input {
    Map cells;
    Features peak{};
    int nets = 0;
    Forecast pins, demand;
};

void add_mean(Features& dst, int offset, const Features& src, int count) {
    for (int j = 0; j < channels; ++j) dst[offset + j] += src[j] / count;
}

// A fixed cross kernel supplies the neighbourhood mean. The CNN learns separate
// centre and surround weights. Net incidence supplies a second, nonlocal mean.
Input extract(const Board& b) {
    const Box box = b.outline_bbox();
    const double w = (box.x1 - box.x0) / side, h = (box.y1 - box.y0) / side;
    if (!(w >= 1 && h >= 1 && valid_length_um(w) && valid_length_um(h)) ||
        b.layers.empty() || b.layers.size() > 64)
        throw std::invalid_argument("Check the outline and the copper layers.");
    const int layers = static_cast<int>(b.layers.size());
    const double area = w * h;
    auto tile = [&](Vec2 p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) throw std::invalid_argument("Check pad coordinates.");
        const auto bin = [](double v) { return static_cast<int>(std::clamp(v, 0., side - 1.)); };
        return bin((p.x - box.x0) / w) + side * bin((p.y - box.y0) / h);
    };
    Input in;
    in.cells.resize(plane * layers);
    std::map<std::string, std::vector<const Pad*>> parts;
    for (const auto& p : b.pads) {
        parts[p.ref].push_back(&p);
        for (int l = 0; l < layers; ++l)
            if (p.on_layer(l)) in.cells[l * plane + tile(p.pos)][0] += 1e6 / area;
    }
    // Use the nearest same-package pad of an array as its local escape pitch.
    for (const auto& [ref, pads] : parts) {
        if (ref.empty() || pads.size() < 4) continue;
        for (const Pad* p : pads) {
            double pitch = kMaxLengthUm;
            for (const Pad* other : pads)
                if (other != p) pitch = std::min(pitch, norm(other->pos - p->pos));
            for (int l = 0; l < layers; ++l) {
                if (!p->on_layer(l)) continue;
                auto& escape = in.cells[l * plane + tile(p->pos)][3];
                escape = std::max(escape, (b.default_width + 2 * b.default_clearance) / std::max(1., pitch));
            }
        }
    }
    std::vector<std::set<int>> edges;
    for (const auto& n : b.nets) {
        if (n.pads.size() < 2) continue;
        ++in.nets;
        Box bounds;
        auto& nodes = edges.emplace_back();
        for (int index : n.pads) {
            const auto& p = b.pads.at(index);
            bounds.add(p.pos);
            for (int l = 0; l < layers; ++l)
                if (p.on_layer(l)) nodes.insert(l * plane + tile(p.pos));
        }
        const int a = tile({bounds.x0, bounds.y0}), z = tile({bounds.x1, bounds.y1});
        const double hpwl = bounds.x1 - bounds.x0 + bounds.y1 - bounds.y0;
        const double width = std::max(n.min_width, n.width > 0 ? n.width : b.default_width);
        const double track = width + 2 * (n.clearance > 0 ? n.clearance : b.default_clearance);
        // Spread the inflated wire area over whole bins so a straight net has finite demand.
        const int bins = (z % side - a % side + 1) * (z / side - a / side + 1);
        const double rudy = hpwl * track / (area * bins * layers);
        for (int l = 0; l < layers; ++l)
            for (int y = a / side; y <= z / side; ++y)
                for (int x = a % side; x <= z % side; ++x) {
                    auto& c = in.cells[l * plane + y * side + x];
                    c[1] += rudy;
                    c[4] = std::max(c[4], track / 1000);
                }
    }

    // Approximate occupied area by clipped obstacle boxes. These are features only.
    auto block = [&](Box obstacle, int layer) {
        if (obstacle.empty()) return;
        const int a = tile({obstacle.x0, obstacle.y0}), z = tile({obstacle.x1, obstacle.y1});
        for (int l = 0; l < layers; ++l) {
            if (layer != -1 && l != layer) continue;
            for (int y = a / side; y <= z / side; ++y)
                for (int x = a % side; x <= z % side; ++x) {
                    const double u = box.x0 + x * w, v = box.y0 + y * h;
                    const double dx = std::min(u + w, obstacle.x1) - std::max(u, obstacle.x0);
                    const double dy = std::min(v + h, obstacle.y1) - std::max(v, obstacle.y0);
                    auto& occupied = in.cells[l * plane + y * side + x][2];
                    occupied = std::min(1., occupied + std::max(0., dx) * std::max(0., dy) / area);
                }
        }
    };
    for (const auto& k : b.keepouts) block(k.shape.bbox(), k.layer);
    for (const auto& v : b.fixed_vias) {
        const auto span = effective_via_span(b, v);
        const double r = b.vias.at(v.padstack).diameter / 2 + b.default_clearance;
        for (int l = 0; l < layers; ++l)
            if (span.contains(l)) block(Shape::circle(v.pos, r).bbox(), l);
    }
    for (const auto& wire : b.fixed_wires)
        for (std::size_t i = 1; i < wire.pts.size(); ++i)
            block(Shape::capsule(wire.pts[i - 1], wire.pts[i], wire.width / 2).bbox(), wire.layer);

    for (int i = 0; i < layers * plane; ++i) {
        auto& c = in.cells[i];
        const int y = i % plane / side;
        const Vec2 centre{box.x0 + (i % side + .5) * w, box.y0 + (y + .5) * h};
        if (!b.inside_outline(centre)) c[2] = 1;
        c[5] = layers;
        c[6] = area / 1e6;
        const double pressure = (c[1] + .15 * c[0] + c[3]) / std::max(.05, 1 - c[2]);
        for (double& value : c) {
            if (!(value >= 0 && std::isfinite(value))) throw std::invalid_argument("Check the routing rules.");
            value = squash(value);
        }
        in.pins.congestion.push_back(c[0]);
        in.demand.congestion.push_back(squash(pressure));
    }
    std::vector<int> degree(in.cells.size());
    for (const auto& nodes : edges)
        for (int i : nodes) ++degree[i];
    for (const auto& nodes : edges) {
        Features message{};
        for (int i : nodes) add_mean(message, 0, in.cells[i], static_cast<int>(nodes.size()));
        for (int i : nodes) add_mean(in.cells[i], 2 * channels, message, degree[i]);
    }
    for (int i = 0; i < layers * plane; ++i) {
        auto& c = in.cells[i];
        for (int step : {-side, -1, 1, side}) {
            const int j = i + step;
            if (j < 0 || j >= layers * plane || j / plane != i / plane) continue;
            if (std::abs(step) == 1 && j / side != i / side) continue;
            add_mean(c, channels, in.cells[j], 4);
        }
        for (int k = 0; k < dimensions; ++k) in.peak[k] = std::max(in.peak[k], c[k]);
    }
    std::ostringstream frozen;
    frozen.imbue(std::locale::classic());
    frozen << std::setprecision(17) << schema << ' ' << in.nets << ' ' << box.x0 << ' ' << box.y0;
    if (b.input) frozen << ' ' << b.input->source.sha256;
    for (const auto& p : b.pads) frozen << ' ' << p.pos.x << ' ' << p.pos.y << ' ' << p.net;
    for (const auto& c : in.cells)
        for (double value : c) frozen << ' ' << value;
    in.pins.feature_sha256 = in.demand.feature_sha256 = input_sha256(frozen.str());
    for (auto* f : {&in.pins, &in.demand})
        f->risk = *std::max_element(f->congestion.begin(), f->congestion.end());
    return in;
}

// Each sample is one tile or a whole layer stack. A board pools each learned
// filter over all tiles. A masked label never supplies a gradient.
struct Sample {
    std::span<const Features> cells;
    const Features& peak;
    double target;
};

constexpr int rounds = 12, filters = 6;
struct Head {
    double bias = 0;
    struct Stump {
        int channel = 0;
        double split = 0, left = 0, right = 0;
        double operator()(const Features& p) const { return p[channel] < split ? left : right; }
    };
    std::array<Stump, rounds> trees{};
    struct Filter {
        Features weights{};
        double bias = 0, output = 0;
    };
    std::array<Filter, filters> kernel{};
};

void boost(Head& head, const std::vector<Sample>& data) {
    std::vector<double> residual;
    for (const auto& s : data) residual.push_back(s.target - head.bias);
    for (auto& tree : head.trees) {
        double best = -1;
        for (int j = 0; j < dimensions; ++j) {
            // Fixed bin boundaries and first-best ties make training reproducible.
            for (int bin = 1; bin < 16; ++bin) {
                const double split = bin / 16.;
                double sum[2]{}, count[2]{};
                for (std::size_t i = 0; i < data.size(); ++i) {
                    const int k = data[i].peak[j] < split ? 0 : 1;
                    sum[k] += residual[i];
                    ++count[k];
                }
                if (!count[0] || !count[1]) continue;
                const double gain = square(sum[0]) / count[0] + square(sum[1]) / count[1];
                if (gain > best) {
                    best = gain;
                    tree = {j, split, .2 * sum[0] / count[0], .2 * sum[1] / count[1]};
                }
            }
        }
        for (std::size_t i = 0; i < data.size(); ++i) residual[i] -= tree(data[i].peak);
    }
}

// The reference path uses only ordered arithmetic. The derivative of softsign
// is (1 - abs(softsign)) squared. A tied maximum goes to the first tile.
double neural(const Head& head, std::span<const Features> cells, Head* gradient = nullptr, double target = 0) {
    std::array<const Features*, filters> winners{};
    std::array<double, filters> activation{};
    double score = head.bias;
    for (int k = 0; k < filters; ++k) {
        const auto& f = head.kernel[k];
        double best = 0;
        for (const auto& c : cells) {
            double v = f.bias;
            for (int j = 0; j < dimensions; ++j) v += f.weights[j] * c[j];
            if (!winners[k] || v > best) {
                best = v;
                winners[k] = &c;
            }
        }
        activation[k] = best / (1 + std::abs(best));
        score += activation[k] * f.output;
    }
    if (gradient) {
        const double error = score - target;
        gradient->bias += error;
        for (int k = 0; k < filters; ++k) {
            auto& g = gradient->kernel[k];
            g.output += error * activation[k];
            const double delta = error * head.kernel[k].output * square(1 - std::abs(activation[k]));
            g.bias += delta;
            for (int j = 0; j < dimensions; ++j) g.weights[j] += delta * (*winners[k])[j];
        }
    }
    return score;
}

Head fit(Arm arm, const std::vector<Sample>& data) {
    Head head;
    for (const auto& s : data) head.bias += s.target;
    head.bias /= data.size();
    if (arm == Arm::Gbdt) {
        boost(head, data);
        return head;
    }
    // Train the centre, raster and net kernels by full-batch descent. The two
    // ablations keep the initialization and labels of the combined graph model.
    auto active = [&](int j) {
        if (j < channels) return true;
        if (j < 2 * channels) return arm != Arm::NoRaster;
        return arm != Arm::Cnn && arm != Arm::NoEdges;
    };
    for (int k = 0; k < filters; ++k) {
        auto& f = head.kernel[k];
        f.output = k % 2 ? .25 : -.25;
        for (int j = 0; j < dimensions; ++j)
            if (active(j)) f.weights[j] = ((k * 31 + j * 17 + k * j * 7) % 29 - 14) / 40.;
    }
    const double step = .16 / data.size();
    for (int epoch = 0; epoch < 64; ++epoch) {
        Head gradient;
        for (const auto& s : data) neural(head, s.cells, &gradient, s.target);
        head.bias -= step * gradient.bias;
        for (int k = 0; k < filters; ++k) {
            auto& f = head.kernel[k];
            const auto& g = gradient.kernel[k];
            f.output -= step * g.output;
            f.bias -= step * g.bias;
            for (int j = 0; j < dimensions; ++j)
                if (active(j)) f.weights[j] -= step * g.weights[j];
        }
    }
    return head;
}

struct Model {
    Arm arm = Arm::Gbdt;
    long long budget = 0;
    Features low{}, high{};
    int min_nets = 0, max_nets = 0;
    bool has_map = false;
    Head board, cell;
};

// A bounded, locale-independent text format. No executable model or external references.
std::string encode(const Model& m) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << input_sha256(schema) << ' ' << static_cast<int>(m.arm) << ' '
        << m.budget << ' ' << m.min_nets << ' ' << m.max_nets << ' ' << m.has_map;
    for (int j = 0; j < dimensions; ++j) out << ' ' << m.low[j] << ' ' << m.high[j];
    for (const auto* head : {&m.board, &m.cell}) {
        out << '\n' << head->bias;
        if (m.arm == Arm::Gbdt) {
            for (auto t : head->trees) out << ' ' << t.channel << ' ' << t.split << ' ' << t.left << ' ' << t.right;
        } else {
            for (const auto& f : head->kernel) {
                out << ' ' << f.bias << ' ' << f.output;
                for (double w : f.weights) out << ' ' << w;
            }
        }
    }
    return out.str() + "\nend";
}

bool decode(std::string_view bytes, std::string_view approved, long long budget, Model& m) {
    if (bytes.empty() || bytes.size() > 16384 || approved != input_sha256(bytes)) return false;
    std::istringstream in{std::string(bytes)};
    in.imbue(std::locale::classic());
    int arm = 0;
    std::string digest;
    if (!(in >> digest >> arm >> m.budget >> m.min_nets >> m.max_nets >> m.has_map) ||
        digest != input_sha256(schema) || arm < static_cast<int>(Arm::Gbdt) || arm > static_cast<int>(Arm::NoRaster) ||
        budget != m.budget || m.min_nets < 0 || m.min_nets > m.max_nets) return false;
    m.arm = static_cast<Arm>(arm);
    for (int j = 0; j < dimensions; ++j)
        if (!(in >> m.low[j] >> m.high[j]) || !(0 <= m.low[j] && m.low[j] <= m.high[j] && m.high[j] <= 1))
            return false;
    auto weight = [&](double& w) { return (in >> w) && std::abs(w) <= 64; };
    for (auto* head : {&m.board, &m.cell}) {
        if (!weight(head->bias)) return false;
        if (m.arm == Arm::Gbdt) {
            for (auto& t : head->trees)
                if (!(in >> t.channel) || t.channel < 0 || t.channel >= dimensions ||
                    !weight(t.split) || !weight(t.left) || !weight(t.right)) return false;
        } else {
            for (auto& f : head->kernel) {
                if (!weight(f.bias) || !weight(f.output)) return false;
                for (auto& w : f.weights)
                    if (!weight(w)) return false;
            }
        }
    }
    std::string end;
    return (in >> end) && end == "end" && in.eof();
}

Forecast infer(const Input& input, const Model& m) {
    Forecast result = input.demand;
    result.status = Status::Sparse;
    if (input.nets < 2) return result;
    result.status = Status::OutsideRange;
    if (input.nets < m.min_nets || input.nets > m.max_nets) return result;
    for (int j = 0; j < dimensions; ++j)
        if (input.peak[j] < m.low[j] || input.peak[j] > m.high[j]) return result;
    auto score = [&](const Head& head, std::span<const Features> cells, const Features& peak) {
        double p = head.bias;
        if (m.arm == Arm::Gbdt) {
            for (const auto& tree : head.trees) p += tree(peak);
        } else {
            p = neural(head, cells);
        }
        return std::clamp(p, 0., 1.);
    };
    const double risk = score(m.board, input.cells, input.peak);
    result.status = Status::Uncertain;
    if (std::abs(risk - .5) < .05) return result;
    result.status = Status::Estimated;
    result.clean_probability = 1 - risk;
    result.risk = risk;
    result.learned_map = m.has_map;
    if (m.has_map) {
        for (std::size_t i = 0; i < input.cells.size(); ++i)
            result.congestion[i] = score(m.cell, {&input.cells[i], 1}, input.cells[i]);
    }
    return result;
}

}  // namespace

Forecast predict(const Board& b, long long budget, std::string_view weights, std::string_view approved) {
    auto input = extract(b);
    Model m;
    if (budget <= 0 || !decode(weights, approved, budget, m)) return input.demand;
    return infer(input, m);
}

std::string floorplan_svg(const Board& b, const Forecast& f, int layer) {
    if (layer < 0 || static_cast<std::size_t>(layer) >= b.layers.size() ||
        f.congestion.size() != b.layers.size() * plane || f.feature_sha256 != extract(b).demand.feature_sha256)
        throw std::invalid_argument("Check the forecast layer.");
    const Box box = b.outline_bbox();
    const double w = (box.x1 - box.x0) / side, h = (box.y1 - box.y0) / side;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 800 850\">"
        << "<text x=\"8\" y=\"30\">Layer " << layer << " | Advisory | Clean route probability ";
    if (f.clean_probability) out << *f.clean_probability;
    else out << "unknown";
    out << (f.learned_map ? " | Model" : " | Demand control") << "</text>\n";
    for (int i = 0; i < plane; ++i) {
        const double p = f.congestion[layer * plane + i];
        out << "<rect x=\"" << i % side * 100 << "\" y=\"" << 750 - i / side * 100
            << "\" width=\"100\" height=\"100\" fill=\"#d34221\" fill-opacity=\"" << p
            << "\" stroke=\"#aaa\"><title>Congestion " << p << "</title></rect>\n";
    }
    for (const auto& p : b.pads)
        if (p.on_layer(layer))
            out << "<circle cx=\"" << (p.pos.x - box.x0) * 100 / w << "\" cy=\""
                << 50 + (box.y1 - p.pos.y) * 100 / h << "\" r=\"3\"/>\n";
    return out.str() + "</svg>\n";
}

namespace {

std::vector<double> ranks(const std::vector<double>& values) {
    std::vector<std::size_t> order(values.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return values[a] < values[b]; });
    std::vector<double> rank(values.size());
    for (std::size_t i = 0; i < order.size();) {
        auto end = i + 1;
        while (end < order.size() && values[order[end]] == values[order[i]]) ++end;
        const double centred = (double(i) + double(end) - double(order.size())) * .5;
        while (i < end) rank[order[i++]] = centred;
    }
    return rank;
}

}  // namespace

Metrics calibration(std::span<const Observation> rows) {
    Metrics m;
    double brier = 0;
    std::array<double, 10> bins{};
    std::vector<double> risks, actual;
    for (const auto& row : rows) {
        if (!row.failed) {
            ++m.masked;
            continue;
        }
        if (!row.risk) continue;
        const double p = *row.risk;
        if (!(p >= 0 && p <= 1)) throw std::invalid_argument("Risk must be a probability.");
        risks.push_back(p);
        actual.push_back(*row.failed);
        brier += square(p - actual.back());
        bins[std::min(9, static_cast<int>(10 * p))] += p - actual.back();
    }
    m.scored = risks.size();
    const auto known = rows.size() - m.masked;
    if (known) m.abstention_rate = double(known - m.scored) / known;
    if (!m.scored) return m;
    m.brier = brier / m.scored;
    double error = 0;
    for (double bin : bins) error += std::abs(bin);
    m.ece = error / m.scored;
    const auto a = ranks(risks), b = ranks(actual);
    const auto dot = [](const auto& x, const auto& y) {
        return std::inner_product(x.begin(), x.end(), y.begin(), 0.);
    };
    const double scale = std::sqrt(dot(a, a) * dot(b, b));
    if (scale > 0) m.spearman = dot(a, b) / scale;
    return m;
}

namespace {

struct Row {
    const Example* example;
    Input input;
    std::optional<bool> failed;
};

struct Scores {
    std::vector<Observation> rows;
    double loss = 0;
    int predicted = 0, actual = 0, hits = 0;

    void add(const Row& row, const Forecast& f, bool abstained) {
        rows.push_back({abstained ? std::nullopt : std::optional(f.risk), row.failed});
        if (row.failed) loss += square(f.risk - *row.failed);
        const auto& labels = row.example->outcome.hotspots;
        for (std::size_t i = 0; i < labels.size(); ++i) {
            if (!labels[i]) continue;
            const bool hot = f.congestion[i] >= .5;
            predicted += hot;
            actual += *labels[i];
            hits += hot && *labels[i];
        }
    }

    Metrics metrics() const {
        auto m = calibration(rows);
        if (predicted) m.precision = double(hits) / predicted;
        if (actual) m.recall = double(hits) / actual;
        return m;
    }
};

Model train(const std::vector<Row>& rows, Arm arm, long long budget) {
    Model m;
    m.arm = arm;
    m.budget = budget;
    m.low.fill(1);
    m.min_nets = std::numeric_limits<int>::max();
    std::vector<Sample> boards, tiles;
    bool clean = false, failed = false;
    for (const auto& row : rows) {
        const auto& input = row.input;
        if (row.failed) {
            boards.push_back({input.cells, input.peak, double(*row.failed)});
            clean |= !*row.failed;
            failed |= *row.failed;
            m.min_nets = std::min(m.min_nets, input.nets);
            m.max_nets = std::max(m.max_nets, input.nets);
            for (int j = 0; j < dimensions; ++j) {
                m.low[j] = std::min(m.low[j], input.peak[j]);
                m.high[j] = std::max(m.high[j], input.peak[j]);
            }
        }
        const auto& labels = row.example->outcome.hotspots;
        for (std::size_t i = 0; i < labels.size(); ++i) {
            if (!labels[i]) continue;
            const auto& c = input.cells[i];
            tiles.push_back({{&c, 1}, c, double(*labels[i])});
        }
    }
    if (!clean || !failed) throw std::invalid_argument("Supply measured successes and failures.");
    // A one-class map cannot distinguish hot cells. Keep the physical control.
    m.has_map = std::any_of(tiles.begin(), tiles.end(), [](const Sample& s) { return s.target == 1; }) &&
                std::any_of(tiles.begin(), tiles.end(), [](const Sample& s) { return s.target == 0; });
    m.board = fit(arm, boards);
    if (m.has_map) m.cell = fit(arm, tiles);
    return m;
}

}  // namespace

Comparison compare(std::span<const Example> training, std::span<const Example> held_out, long long budget) {
    std::set<std::string> inputs, families;
    auto prepare = [&](std::span<const Example> examples, bool fit_split) {
        std::vector<Row> rows;
        for (const auto& e : examples) {
            if (!(fit_split ? e.allow_training : e.allow_evaluation))
                throw std::invalid_argument("The example lacks permission for this split.");
            const auto& o = e.outcome;
            if (budget <= 0 || o.budget != budget || e.input_sha256 != o.input_sha256 ||
                e.input_sha256.size() != 64 || e.input_sha256.find_first_not_of("0123456789abcdef") != std::string::npos ||
                !inputs.insert(e.input_sha256).second || e.family.empty() || (!fit_split && families.contains(e.family)))
                throw std::invalid_argument("Check the input digest, family and expansion budget.");
            if (fit_split) families.insert(e.family);
            if ((!o.hotspots.empty() && o.hotspots.size() != plane * e.board.layers.size()) ||
                o.open_connections.value_or(0) < 0 ||
                o.overflow.value_or(0) < 0 || o.new_drc.value_or(0) < 0)
                throw std::invalid_argument("Check the route measurements.");
            std::optional<bool> failed;
            if (o.open_connections && o.overflow && o.new_drc)
                failed = *o.open_connections || *o.overflow || *o.new_drc;
            auto input = extract(e.board);
            if (input.demand.feature_sha256 != o.feature_sha256)
                throw std::invalid_argument("The outcome does not match the pre-route features.");
            rows.push_back({&e, std::move(input), failed});
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
            return a.example->input_sha256 < b.example->input_sha256;
        });
        return rows;
    };
    const auto fit_rows = prepare(training, true);
    const auto test_rows = prepare(held_out, false);
    Comparison report;
    std::map<Arm, std::map<std::string, double>> losses;
    for (const auto arm : {Arm::Pins, Arm::Demand, Arm::Gbdt, Arm::Cnn, Arm::Gnn, Arm::NoEdges, Arm::NoRaster}) {
        auto& trial = report.trials[arm];
        const bool learned = arm != Arm::Pins && arm != Arm::Demand;
        Model model;
        if (learned) {
            model = train(fit_rows, arm, budget);
            trial.weights = encode(model);
        }
        Scores all;
        std::map<std::string, Scores> family, size;
        for (const auto& row : test_rows) {
            const auto& e = *row.example;
            const auto f = learned ? infer(row.input, model) : arm == Arm::Pins ? row.input.pins : row.input.demand;
            const bool abstained = learned && !f.clean_probability;
            all.add(row, f, abstained);
            family[e.family].add(row, f, abstained);
            size[e.board.pads.size() < 100 ? "<100 pads" : ">=100 pads"].add(row, f, abstained);
            if (row.failed) losses[arm][e.input_sha256] = square(f.risk - *row.failed);
        }
        trial.overall = all.metrics();
        double total = 0;
        std::size_t measured = 0;
        for (const auto& [key, group] : family) {
            const auto m = group.metrics();
            trial.by_family[key] = m;
            const auto n = group.rows.size() - m.masked;
            if (n) {
                total += group.loss / n;
                ++measured;
            }
        }
        if (measured) trial.primary_brier = total / measured;
        for (const auto& [key, group] : size) trial.by_size[key] = group.metrics();
    }
    if (report.trials.at(Arm::Pins).primary_brier < report.trials.at(Arm::Demand).primary_brier)
        report.control = Arm::Pins;
    const auto& baseline = report.trials.at(report.control);
    for (auto& [arm, trial] : report.trials) {
        for (const auto& [id, loss] : losses[arm])
            if (loss > losses[report.control].at(id)) trial.losses.push_back(id);
        const auto covered = std::count_if(trial.by_family.begin(), trial.by_family.end(),
                                           [](const auto& entry) { return entry.second.scored > 0; });
        if (!trial.weights.empty() && covered >= 2 && trial.primary_brier < baseline.primary_brier)
            report.improvements.push_back(arm);
    }
    return report;
}

}  // namespace kr::routability
