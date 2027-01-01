// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_vlm_datasheet_digitizer.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <set>

namespace kr::ai_vlm {
namespace {
using Kind = RegionKind;
using State = ConfirmationState;
using I = std::int64_t;
constexpr std::uint64_t scale = 1'000'000;

std::string upper(std::string_view text) {
    std::string result(text);
    for (char& c : result)
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return result;
}

bool inside(OverlayBox a, OverlayBox b) {
    return a.page_index == b.page_index && b.left <= a.left && a.left < a.right && a.right <= b.right &&
           b.top <= a.top && a.top < a.bottom && a.bottom <= b.bottom;
}

std::uint32_t pixel(std::uint64_t v, std::uint32_t extent, bool ceiling) {
    return static_cast<std::uint32_t>((v * extent + (ceiling ? scale - 1 : 0)) / scale);
}

std::string edges(OverlayBox b) {
    return std::to_string(b.page_index) + "/" + std::to_string(b.left) + "/" + std::to_string(b.top) + "/" +
           std::to_string(b.right) + "/" + std::to_string(b.bottom);
}

std::string hash_pixels(std::span<const std::uint8_t> pixels) {
    return input_sha256({reinterpret_cast<const char*>(pixels.data()), pixels.size()});
}

bool safe_text(std::string_view s) {
    return !s.empty() && s.size() <= 128 &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c != 127; }) &&
           s.front() != ' ' && s.back() != ' ';
}

bool pin_number(std::string_view s, const Target& t) {
    const bool ball = t.kind == Kind::BallMap;
    if (ball) {
        if (s.front() < 'A' || s.front() > 'Z' || t.skipped_letters.find(s.front()) != std::string::npos)
            return false;
        s.remove_prefix(1);
    }
    return !s.empty() && s.size() <= (ball ? 2u : 6u) && s.front() != '0' &&
           s.find_first_not_of("0123456789") == std::string_view::npos;
}

struct Unit {
    std::string_view symbol, base;
    int exponent;
};
constexpr Unit units[] = {{"V", "V", 0},    {"mV", "V", -3},     {"A", "A", 0},   {"mA", "A", -3},
                          {"W", "W", 0},    {"degC", "degC", 0}, {"uF", "F", -6}, {"pF", "F", -12},
                          {"MHz", "Hz", 6}, {"F", "F", 0},       {"Hz", "Hz", 0}, {"%", "%", 0}};
const Unit* unit(std::string_view name) {
    for (const auto& u : units)
        if (u.symbol == name) return &u;
    return nullptr;
}

// Parse without floating point, locale, or rounding. Reject trailing garbage,
// excessive precision and values too large for subsequent fixed-point products.
std::optional<I> decimal(std::string_view s, int places, std::string_view suffix = {}) {
    if (!suffix.empty() && s.ends_with(suffix)) {
        s.remove_suffix(suffix.size());
        if (s.ends_with(' ')) s.remove_suffix(1);
    }
    const bool negative = s.starts_with('-');
    if (negative || s.starts_with('+')) s.remove_prefix(1);
    bool dot = false, digit = false;
    I n = 0;
    for (char c : s) {
        if (c == '.' && !dot) {
            dot = true;
            continue;
        }
        if (c < '0' || c > '9' || (dot && --places < 0) || n >= 1'000'000'000'000'000LL) return {};
        n = n * 10 + c - '0';
        digit = true;
    }
    if (!digit || s.ends_with('.')) return {};
    while (places-- > 0) {
        if (n >= 1'000'000'000'000'000LL) return {};
        n *= 10;
    }
    if (n > 1'000'000'000'000'000LL) return {};
    return negative ? -n : n;
}

// Canonical exact SI decimal from millionths of the printed unit.
std::string si(I n, const Unit& u) {
    std::string s = std::to_string(n < 0 ? -n : n);
    const auto places = static_cast<std::size_t>(6 - u.exponent);
    if (places) {
        if (s.size() <= places) s.insert(0, places + 1 - s.size(), '0');
        s.insert(s.size() - places, ".");
        while (s.back() == '0')
            s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    return (n < 0 ? "-" : "") + s;
}

std::optional<I> milli(std::string_view s) {
    auto n = decimal(s, 3);
    if (!n || *n < -1'000'000'000 || *n > 1'000'000'000) return {};
    return n;
}

bool is_pin(Kind k) {
    return k == Kind::Pinout || k == Kind::BallMap;
}
} // namespace

std::optional<RegionKind> detect_region(std::string_view heading) {
    const auto s = upper(heading);
    auto has = [&](auto key) { return s.find(key) != std::string::npos; };
    if (has("BALL MAP") || has("BGA")) return Kind::BallMap;
    if (has("PIN CONFIGURATION") || has("PINOUT") || has("PIN ASSIGN") || has("PIN FUNCTION")) return Kind::Pinout;
    if (has("ABSOLUTE MAXIMUM") || has("ABS MAX")) return Kind::AbsoluteMaximum;
    if (has("DC BIAS") || has("DC-BIAS")) return Kind::DcBias;
    if (has("SAFE OPERATING AREA") || s == "SOA" || has("SOA ")) return Kind::SafeOperatingArea;
    if (has("DERATING")) return Kind::ThermalDerating;
    if (has("EFFICIENCY")) return Kind::Efficiency;
    return {};
}

std::optional<PageCrop> prepare_crop(const RasterPage& p, OverlayBox box) {
    if (p.pdf_sha256.size() != 64 || p.pdf_sha256.find_first_not_of("0123456789abcdef") != std::string::npos ||
        !inside(box, {p.page_index, 0, 0, scale, scale}) ||
        p.page_index >= static_cast<decltype(p.page_index)>(std::numeric_limits<int>::max()) ||
        !p.width || !p.height || p.dpi < 300 || p.dpi > 2400 ||
        std::uint64_t(p.width) * p.height != p.gray8.size() || p.gray8.size() > 128u * 1024 * 1024)
        return {};
    PageCrop c{box,
               pixel(box.left, p.width, false),
               pixel(box.top, p.height, false),
               pixel(box.right, p.width, true),
               pixel(box.bottom, p.height, true),
               p.dpi,
               p.pdf_sha256,
               {},
               {},
               {}};
    const auto size = (c.right - c.left) * (c.bottom - c.top);
    if (size > 16u * 1024 * 1024) return {};
    c.gray8.reserve(size);
    for (auto y = c.top; y < c.bottom; ++y) {
        const auto row = p.gray8.subspan(y * p.width + c.left, c.right - c.left);
        c.gray8.insert(c.gray8.end(), row.begin(), row.end());
    }
    c.page_sha256 = hash_pixels(p.gray8);
    c.crop_sha256 = hash_pixels(c.gray8);
    return c;
}

Digitization digitize(const RasterPage& page, OverlayBox box, const Target& t, const MtmdWorker& worker) {
    Digitization d;
    const auto& caps = worker.capabilities;
    if (!worker.weights_loaded || !worker.projector_loaded) return d;
    if (caps.locality != "100% LOCAL · ZERO NETWORK" || !caps.mtmd || !caps.llamacpp || caps.fixture ||
        !caps.sandbox_enforced || caps.event != ai_worker_proto::Event::capabilities || !worker.infer) {
        d.reason_ = "offline_mtmd_unavailable";
        return d;
    }
    auto crop = prepare_crop(page, box);
    if (!crop) {
        d.reason_ = "invalid_page_region";
        return d;
    }
    Extraction result;
    try {
        result = worker.infer(*crop, t.kind);
    } catch (...) {
        d.reason_ = "mtmd_inference_failed";
        return d;
    }
    d.reason_.clear();
    d.target_ = t;
    d.region_ = box;
    d.width_ = page.width;
    d.height_ = page.height;
    d.dpi_ = page.dpi;
    d.pdf_ = crop->pdf_sha256;
    d.page_ = crop->page_sha256;
    d.crop_ = crop->crop_sha256;
    d.rows_ = std::move(result.rows);
    std::string evidence = d.pdf_ + d.page_ + d.crop_ + edges(box) + "/" + std::to_string(page.width) + "/" +
                           std::to_string(page.height) + "/" + std::to_string(page.dpi) + "/" +
                           std::to_string(int(t.kind));
    evidence += "/limit=" + std::to_string(t.soa_limit_watts);
    for (const auto& pin : t.symbol_pins) evidence += "/pin=" + pin;
    for (auto& cell : result.cells) {
        evidence += "|" + edges(cell.box) + ":" + std::to_string(cell.text.size()) + ":" + cell.text + ":" +
                    std::to_string(cell.confidence);
        d.cells_.push_back({std::move(cell), State::PendingReview});
    }
    for (const auto& row : d.rows_) {
        evidence += ";";
        for (auto i : row)
            evidence += "/" + std::to_string(i);
    }
    d.audit_ = input_sha256(evidence);
    d.validate();
    return d;
}

void Digitization::validate() {
    status_ = DigitizeStatus::Refused;
    facts_.clear();
    warnings_.clear();
    samples_.clear();
    error_ = "invalid_cells";
    if (rows_.empty() || cells_.empty()) return;
    for (const auto& c : cells_)
        if (!inside(c.box, region_) || !safe_text(c.text) || c.confidence < -1 || c.confidence > 100) return;
    std::vector<bool> used(cells_.size());
    for (const auto& row : rows_)
        for (auto i : row) {
            if (i >= cells_.size()) return;
            used[i] = true;
        }
    if (std::find(used.begin(), used.end(), false) != used.end()) return;
    auto value = [&](std::size_t r, std::size_t c) -> const std::string& { return cells_[rows_[r][c]].text; };
    const auto kind = target_.kind;
    if (is_pin(kind)) {
        error_ = "pin_count";
        if (rows_.size() != target_.symbol_pin_count) return;
        std::set<std::string> pins;
        bool power = false, ground = false;
        error_ = "invalid_or_duplicate_pin";
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].size() != 2 || rows_[i][0] == rows_[i][1] || !pin_number(value(i, 0), target_) ||
                !pins.insert(value(i, 0)).second)
                return;
            const auto name = upper(value(i, 1));
            power |= name.starts_with("VDD") || name.starts_with("VCC") || name == "VIN" || name == "VBAT";
            ground |= name == "GND" || name == "AGND" || name == "DGND" || name == "VSS";
            facts_.push_back(value(i, 0) + " " + value(i, 1));
        }
        if (!target_.symbol_pins.empty()) {
            error_ = "symbol_pin_mismatch";
            if (target_.symbol_pins.size() != pins.size()) return;
            for (const auto& id : target_.symbol_pins)
                if (!pins.erase(id)) return;
        }
        if (!power) warnings_.push_back("missing_power_assignment");
        if (!ground) warnings_.push_back("missing_ground_assignment");
    } else if (kind == Kind::AbsoluteMaximum) {
        // Each row and column must have a common interior line. A cell can
        // span consecutive rows in one column. It must cover all those lines.
        error_ = "rating_alignment";
        std::array<unsigned, 5> left{}, right{};
        right.fill(region_.right);
        unsigned previous = 0;
        std::vector<std::size_t> last(cells_.size(), 0);
        for (std::size_t r = 0; r < rows_.size(); ++r) {
            const auto& row = rows_[r];
            if (row.size() != 5) return;
            unsigned top = 0, bottom = region_.bottom, edge = 0;
            for (std::size_t col = 0; col < row.size(); ++col) {
                const auto i = row[col];
                const auto b = cells_[i].box;
                if (b.left < edge || (last[i] && (last[i] != r || rows_[r - 1][col] != i))) return;
                last[i] = r + 1;
                edge = b.right;
                left[col] = std::max(left[col], b.left);
                right[col] = std::min(right[col], b.right);
                if (left[col] >= right[col]) return;
                top = std::max(top, b.top);
                bottom = std::min(bottom, b.bottom);
                if (r && rows_[r - 1][col] != i && cells_[rows_[r - 1][col]].box.bottom > b.top) return;
            }
            if (top >= bottom || top < previous) return;
            previous = bottom;
        }
        std::map<std::string, std::string_view> dimensions;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            error_ = "rating_unit";
            const auto& property = value(i, 0);
            const Unit* u = unit(value(i, 4));
            if (!u || u->base == "%" || dimensions.emplace(property, u->base).first->second != u->base) return;
            // Explicit property labels and a trusted symbolic schema are
            // independent evidence. Neither may contradict the unit cell.
            const auto label = upper(property);
            for (const auto& [name, base] : {std::pair{"VOLTAGE", "V"},
                                             {"CURRENT", "A"},
                                             {"POWER", "W"},
                                             {"TEMPERATURE", "degC"},
                                             {"FREQUENCY", "Hz"},
                                             {"CAPACITANCE", "F"}}) {
                if ((label == name || label.ends_with(std::string(" ") + name)) && u->base != base) return;
            }
            auto expected = target_.expected_units.find(property);
            if (expected != target_.expected_units.end()) {
                const auto* required = unit(expected->second);
                if (!required || required->base != u->base) return;
            }
            error_ = "rating_range";
            const auto lo = decimal(value(i, 1), 6, u->symbol);
            const auto typ = decimal(value(i, 2), 6, u->symbol);
            const auto hi = decimal(value(i, 3), 6, u->symbol);
            if (!lo || !typ || !hi || *lo > *typ || *typ > *hi || (u->base == "degC" && *lo < -273'150'000) ||
                ((u->base == "F" || u->base == "Hz") && *lo < 0))
                return;
            facts_.push_back(property + " min=" + si(*lo, *u) + " typ=" + si(*typ, *u) + " max=" + si(*hi, *u) +
                             " " + std::string(u->base));
        }
    } else {
        error_ = "curve_axes";
        const bool thermal = kind == Kind::ThermalDerating;
        const bool soa = kind == Kind::SafeOperatingArea;
        if ((!soa && !thermal && kind != Kind::DcBias && kind != Kind::Efficiency) || rows_.size() < 4 ||
            rows_[0].size() != (thermal ? 5u : 4u) || rows_[1].size() != 4)
            return;
        I low[2], high[2];
        for (std::size_t a = 0; a < 2; ++a) {
            auto l = milli(value(a, 0)), h = milli(value(a, 1));
            const auto& mode = value(a, 2);
            if (!l || !h || *l >= *h || (mode != "linear" && mode != "log") || (mode == "log" && *l <= 0) ||
                !unit(value(a, 3)))
                return;
            low[a] = *l;
            high[a] = *h;
            facts_.push_back(std::string(a ? "Y " : "X ") + value(a, 0) + ".." + value(a, 1) + " " + mode +
                             " " + value(a, 3));
        }
        const auto& xunit = value(0, 3);
        const auto& yunit = value(1, 3);
        I knee = low[0];
        if (thermal) {
            const auto k = milli(value(0, 4));
            if (!k || *k < low[0] || *k > high[0] || xunit != "degC" || low[0] < -273150 ||
                (yunit != "%" && yunit != "W" && yunit != "A" && yunit != "mA"))
                return;
            knee = *k;
            facts_[0] += " knee=" + value(0, 4);
        } else if (soa) {
            if (target_.soa_limit_watts < 0 || xunit != "V" || unit(yunit)->base != "A" || low[0] < 0 || low[1] < 0) return;
        } else if (yunit != "%" || low[0] < 0 ||
                   (kind == Kind::DcBias && unit(xunit)->base != "V") ||
                   (kind == Kind::Efficiency && unit(xunit)->base != "A" && xunit != "W" &&
                    unit(xunit)->base != "V" && xunit != "%"))
            return;
        error_ = "curve_sample";
        for (std::size_t i = 2; i < rows_.size(); ++i) {
            if (rows_[i].size() != 2) return;
            const auto x = milli(value(i, 0)), y = milli(value(i, 1));
            if (!x || !y || *x < low[0] || *x > high[0] || *y < low[1] || *y > high[1] || *y < 0 ||
                (kind == Kind::DcBias && *y == 0) ||
                (yunit == "%" && *y > (kind == Kind::DcBias ? 105000 : 100000)))
                return;
            if (soa && target_.soa_limit_watts) {
                // X is in mV. Y is in mA or microamperes. Each factor is at most 1e9.
                const I divisor = yunit == "A" ? 1'000'000 : 1'000'000'000;
                if (*x * *y > target_.soa_limit_watts * divisor) return;
            }
            if (!samples_.empty()) {
                auto [px, py] = samples_.back();
                if (*x <= px || ((soa || kind == Kind::DcBias || (thermal && *x > knee)) && *y > py)) return;
            }
            samples_.emplace_back(*x, *y);
            facts_.push_back("x=" + value(i, 0) + " y=" + value(i, 1));
        }
    }
    error_.clear();
    status_ = DigitizeStatus::ReadyForReview;
}

std::vector<std::uint8_t> Digitization::render_review(const RasterPage& page) const {
    if (cells_.empty() || page.pdf_sha256 != pdf_ || page.width != width_ || page.height != height_ ||
        page.dpi != dpi_)
        return {};
    auto crop = prepare_crop(page, region_);
    if (!crop || crop->page_sha256 != page_ || crop->crop_sha256 != crop_) return {};
    std::vector<std::uint8_t> rgba;
    rgba.reserve(crop->gray8.size() * 4);
    for (auto gray : crop->gray8)
        rgba.insert(rgba.end(), {gray, gray, gray, 255});
    // Pending amber, confirmed green, edited blue, rejected red. Shared
    // boxes are drawn in review order with outstanding decisions on top.
    constexpr std::array<std::uint8_t, 3> colors[] = {
        {242, 165, 0}, {0, 160, 94}, {32, 120, 255}, {220, 42, 56}};
    for (State state : {State::UserConfirmed, State::UserEdited, State::PendingReview, State::Rejected}) {
        for (const auto& cell : cells_) {
            if (cell.state != state) continue;
            auto b = cell.box;
            if (!inside(b, region_)) return {};
            auto left = pixel(b.left, width_, false), right = pixel(b.right, width_, true);
            auto top = pixel(b.top, height_, false), bottom = pixel(b.bottom, height_, true);
            auto draw = [&](unsigned x, unsigned y) {
                auto offset = ((y - crop->top) * (crop->right - crop->left) + x - crop->left) * 4;
                const auto& color = colors[int(state)];
                std::copy(color.begin(), color.end(), rgba.begin() + offset);
            };
            for (auto x = left; x < right; ++x) {
                draw(x, top);
                draw(x, bottom - 1);
            }
            for (auto y = top; y < bottom; ++y) {
                draw(left, y);
                draw(right - 1, y);
            }
        }
    }
    return rgba;
}

bool Digitization::review(std::size_t index, ConfirmationState decision, std::string replacement) {
    if (index >= cells_.size() ||
        (decision != State::UserConfirmed && decision != State::UserEdited && decision != State::Rejected) ||
        (decision == State::UserEdited ? !safe_text(replacement) : !replacement.empty()))
        return false;
    auto& cell = cells_[index];
    if (decision == State::UserEdited) cell.text = std::move(replacement);
    cell.state = decision;
    audit_ = input_sha256(audit_ + "/" + std::to_string(index) + "/" + std::to_string(int(decision)) + "/" +
                          cell.text);
    if (decision == State::UserEdited) validate();
    return true;
}

std::optional<I> Digitization::interpolate(I x) const {
    if (status_ != DigitizeStatus::ReadyForReview || samples_.empty() || x < samples_.front().first ||
        x > samples_.back().first)
        return {};
    auto it = std::lower_bound(samples_.begin(), samples_.end(), x, [](auto p, I v) { return p.first < v; });
    if (it->first == x) return it->second;
    const auto [x0, y0] = *(it - 1);
    // Each delta is <= 2e9, so the product fits a signed 64-bit integer.
    return y0 + (it->second - y0) * (x - x0) / (it->first - x0);
}

bool Digitization::confirmed() const {
    return status_ == DigitizeStatus::ReadyForReview && std::ranges::all_of(cells_, [](const auto& c) {
        return c.state == State::UserConfirmed;
    });
}

bool Digitization::commit_to_datasheet_index(ai_memory::DatasheetSpec& sheet) const {
    if (!confirmed() || sheet.pdf_sha256 != pdf_ ||
        sheet.page_count <= static_cast<int>(region_.page_index))
        return false;
    // The data and target are private. Recheck at the write boundary, and
    // publish the whole region in one transaction, including its warnings.
    auto checked = *this;
    checked.validate();
    if (checked.status_ != DigitizeStatus::ReadyForReview) return false;
    auto updated = sheet;
    const int page = static_cast<int>(region_.page_index) + 1;
    const std::string source = "page=" + page_ + " crop=" + crop_ + " audit=" + audit_ +
                               " bbox=" + edges(region_) + " dpi=" + std::to_string(dpi_) +
                               " kind=" + std::to_string(int(target_.kind));
    auto& dest = is_pin(target_.kind)                    ? updated.pin_table
                 : target_.kind == Kind::AbsoluteMaximum ? updated.abs_max_ratings
                                                         : updated.notes;
    for (std::size_t r = 0; r < checked.facts_.size(); ++r) {
        auto citation = source;
        for (const auto i : rows_[r])
            citation += " cell=" + edges(cells_[i].box) + " confidence=" + std::to_string(cells_[i].confidence);
        dest.push_back({checked.facts_[r], page, std::move(citation)});
    }
    for (const auto& warning : checked.warnings_)
        updated.notes.push_back({warning, page, source});
    sheet = std::move(updated);
    return true;
}
} // namespace kr::ai_vlm
