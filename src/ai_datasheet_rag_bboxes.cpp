// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_datasheet_rag_bboxes.hpp"
#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <tuple>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kr::datasheet_rag {
namespace {
namespace fs = std::filesystem;
using View = std::string_view;
using namespace pdf_datasheet;
using bom_datasheet::local_path;
using bom_datasheet::normalize_mpn;

std::string utf8(const fs::path& p) {
    const auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

std::string lower(View text) {
    std::string result(text);
    for (char& c : result)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return result;
}

bool valid(const Chunk& row) {
    const auto& a = row.citation;
    const auto& b = row.media_box;
    for (double v : {a.x0, a.y0, a.x1, a.y1, b[0], b[1], b[2], b[3]})
        if (!std::isfinite(v)) return false;
    return !a.pdf_path.empty() && a.pdf_sha256.size() == 64 && std::isfinite(b[2] - b[0]) &&
           std::isfinite(b[3] - b[1]) && a.page > 0 && a.page <= Limits{}.max_pages && !a.excerpt.empty() &&
           a.x0 >= b[0] && a.y0 >= b[1] && a.x1 <= b[2] && a.y1 <= b[3] && a.x1 > a.x0 && a.y1 > a.y0;
}

// Recheck every component at open time. Pin parent directories on POSIX so a
// concurrent folder replacement cannot redirect the read to another tree.
std::optional<std::string> read_file(const fs::path& path) {
    if (!local_path(path)) return {};
    constexpr auto cap = Limits{}.max_file_bytes;
    std::string bytes;
#ifndef _WIN32
    struct Handle {
        int fd = AT_FDCWD;
        ~Handle() {
            if (fd >= 0) ::close(fd);
        }
    } h;
    for (const auto& part : path) {
        const int next = ::openat(h.fd, part.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (next < 0) return {};
        if (h.fd >= 0) ::close(h.fd);
        h.fd = next;
    }
    struct stat info{};
    if (::fstat(h.fd, &info) || !S_ISREG(info.st_mode) || info.st_size < 0 ||
        static_cast<std::uintmax_t>(info.st_size) > cap)
        return {};
    bytes.resize(static_cast<std::size_t>(info.st_size));
    for (std::size_t offset = 0; offset < bytes.size();) {
        auto n = ::read(h.fd, bytes.data() + offset, bytes.size() - offset);
        if (n <= 0) return {};
        offset += static_cast<std::size_t>(n);
    }
    char extra;
    if (::read(h.fd, &extra, 1) != 0) return {};
#else
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {};
    const auto n = fs::file_size(path, ec);
    if (ec || n > cap) return {};
    std::ifstream in(path, std::ios::binary);
    bytes.resize(static_cast<std::size_t>(n));
    if (!in.read(bytes.data(), static_cast<std::streamsize>(n)) || in.peek() != EOF) return {};
#endif
    return bytes;
}

using Paths = std::set<fs::path>;
void gather(const fs::path& root, Paths& files, Index& out, unsigned depth = 0) {
    std::error_code ec;
    if (depth > 64 || !local_path(root) || !fs::is_directory(root, ec)) {
        out.diagnostics.push_back({root, "unsafe_or_missing_directory"});
        return;
    }
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        std::error_code error;
        const auto type = it->symlink_status(error);
        if (error || !local_path(path))
            out.diagnostics.push_back({path, "unsafe_path"});
        else if (fs::is_directory(type))
            gather(path, files, out, depth + 1);
        else if (lower(utf8(path.extension())) == ".pdf") {
            if (fs::is_regular_file(type))
                files.insert(fs::absolute(path).lexically_normal());
            else
                out.diagnostics.push_back({path, "not_regular"});
        }
    }
    if (ec) out.diagnostics.push_back({root, "directory_read_failed"});
}

using RowKey = std::tuple<std::size_t, double, double>;
RowKey key(const Location& loc) { return {loc.page, loc.y_pt, loc.x_pt}; }

// Match a fact only to the exact first cell that the native table parser
// consumed. All cells on that baseline must be located, including the unit.
void extract_rows(Index& out, const fs::path& path, const Extraction& pdf) {
    std::map<RowKey, const PinSpec*> pins;
    std::map<RowKey, const ElectricalLimit*> limits;
    for (const auto& pin : pdf.pins) pins.emplace(key(pin), &pin);
    for (const auto& rating : pdf.absolute_maximum_ratings) limits.emplace(key(rating), &rating);
    std::map<RowKey, std::pair<Kind, double>> thermal;
    for (const auto& t : pdf.theta_ja_rows) thermal.emplace(key(t), std::pair{Kind::ThetaJA, t.value});
    for (const auto& t : pdf.theta_jc_rows) thermal.emplace(key(t), std::pair{Kind::ThetaJC, t.value});
    std::size_t i = 0;
    for (std::size_t page = 1; page <= pdf.pages.size(); ++page) {
        Kind section = Kind::Text;
        bool unresolved = false;
        if (i == pdf.spans.size() || pdf.spans[i].page != page)
            out.diagnostics.push_back({path, pdf.pages[page - 1].needs_ocr ? "needs_ocr" : "no_text", page});
        while (i < pdf.spans.size() && pdf.spans[i].page == page) {
            const auto& first = pdf.spans[i];
            auto box = first.box;
            std::string text;
            do {
                const auto& cell = pdf.spans[i++];
                if (!cell.box) box.reset();
                if (box) {
                    for (unsigned j : {0u, 1u}) {
                        (*box)[j] = std::min((*box)[j], (*cell.box)[j]);
                        (*box)[j + 2] = std::max((*box)[j + 2], (*cell.box)[j + 2]);
                    }
                }
                if (!text.empty()) text += ' ';
                text += cell.text;
            } while (i < pdf.spans.size() && pdf.spans[i].page == page && pdf.spans[i].y_pt == first.y_pt);

            Chunk row;
            row.baseline = first.y_pt;
            row.media_box = pdf.media_boxes[page - 1];
            if (box)
                row.citation = {path, pdf.pdf_sha256, page, (*box)[0], (*box)[1], (*box)[2], (*box)[3], text};
            if (!valid(row) || text.find("\xef\xbf\xbd") != text.npos) {
                unresolved = true;
                section = Kind::Text;
                continue;
            }
            // Bound the cost of repeating an untrusted identity on every row.
            if (pdf.mpn && pdf.mpn->size() <= 256) row.mpn = *pdf.mpn;
            const auto label = lower(text);
            if (label.find("land pattern") != label.npos || label.find("footprint") != label.npos)
                section = Kind::LandPattern;
            else if (label.find("layout") != label.npos)
                section = Kind::LayoutRule;
            else if (label.starts_with("pin ") || label.starts_with("absolute max") ||
                     label.starts_with("thermal") || label.starts_with("recommended operating") ||
                     label.starts_with("electrical characteristics"))
                section = Kind::Text;
            row.kind = section;
            const auto id = key(first);
            if (auto p = pins.find(id); p != pins.end()) {
                row.kind = Kind::Pin;
                row.pin_number = p->second->number;
                row.name = p->second->name;
            } else if (auto r = limits.find(id); r != limits.end()) {
                row.kind = Kind::AbsoluteMaximum;
                row.name = r->second->parameter;
                row.unit = r->second->unit;
                row.minimum = r->second->min;
                row.typical = r->second->typical;
                row.maximum = r->second->max;
            } else if (auto t = thermal.find(id); t != thermal.end()) {
                row.kind = t->second.first;
                row.typical = t->second.second;
                row.unit = label.ends_with("k/w") ? "K/W" : "C/W";
            }
            out.chunks.push_back(std::move(row));
        }
        if (unresolved) out.diagnostics.push_back({path, "unresolved_geometry_or_text", page});
    }
}

// Versioned, little-endian, content-addressed records. Paths never come from
// the cache. A rename or a second copy reuses the bytes under its own path.
struct BadCache {};
struct Codec {
    std::string* output;
    View input;
    std::uint64_t integer(std::uint64_t n = 0) {
        if (output) {
            for (int i = 0; i < 64; i += 8) output->push_back(static_cast<char>((n >> i) & 255));
            return n;
        }
        if (input.size() < 8) throw BadCache{};
        n = 0;
        for (int i = 0; i < 64; i += 8) {
            n |= std::uint64_t(static_cast<unsigned char>(input.front())) << i;
            input.remove_prefix(1);
        }
        return n;
    }
    void string(std::string& s) {
        const auto n = integer(s.size());
        if (output)
            output->append(s);
        else {
            if (n > input.size()) throw BadCache{};
            s.assign(input.substr(0, n));
            input.remove_prefix(n);
        }
    }
    void real(double& v) {
        v = std::bit_cast<double>(integer(std::bit_cast<std::uint64_t>(v)));
        if (!std::isfinite(v)) throw BadCache{};
    }
    void transfer(Index& index, const fs::path& path, const std::string& hash) {
        const auto count = integer(index.chunks.size());
        if (count > 250000) throw BadCache{};
        for (std::size_t i = 0; i < count; ++i) {
            auto& row = output ? index.chunks[i] : index.chunks.emplace_back();
            auto& a = row.citation;
            a.page = integer(a.page);
            if (!output) {
                a.pdf_path = path;
                a.pdf_sha256 = hash;
            }
            real(a.x0);
            real(a.y0);
            real(a.x1);
            real(a.y1);
            for (auto& v : row.media_box) real(v);
            real(row.baseline);
            string(a.excerpt);
            const auto kind = integer(static_cast<unsigned>(row.kind));
            if (kind > static_cast<unsigned>(Kind::LayoutRule) || !valid(row)) throw BadCache{};
            row.kind = static_cast<Kind>(kind);
            string(row.mpn);
            string(row.pin_number);
            string(row.name);
            string(row.unit);
            for (auto* v : {&row.minimum, &row.typical, &row.maximum})
                if (integer(v->has_value())) {
                    if (!output) v->emplace();
                    real(**v);
                }
        }
        const auto issues = integer(index.diagnostics.size());
        if (issues > 2 * Limits{}.max_pages) throw BadCache{};
        for (std::size_t i = 0; i < issues; ++i) {
            auto& d = output ? index.diagnostics[i] : index.diagnostics.emplace_back();
            if (!output) d.path = path;
            string(d.code);
            d.page = integer(d.page);
        }
        if (!input.empty()) throw BadCache{};
    }
};

bool load_cache(Index& file, const fs::path& cache, const fs::path& path, const std::string& hash) {
    auto bytes = read_file(cache);
    if (!bytes || bytes->size() < 128 || bytes->compare(64, 64, hash) ||
        input_sha256(View(*bytes).substr(64)) != bytes->substr(0, 64))
        return false;
    try {
        Codec{nullptr, View(*bytes).substr(128)}.transfer(file, path, hash);
        return true;
    } catch (BadCache) {
        file = {};
        return false;
    }
}

bool save_cache(Index& file, const fs::path& cache, const std::string& hash) {
    std::string data = hash;
    Codec{&data, {}}.transfer(file, {}, hash);
    if (data.size() > Limits{}.max_file_bytes - 64) return false;
    const auto digest = input_sha256(data);
    auto tmp = cache;
    tmp += ".tmp";
#ifdef _WIN32
    auto* out = _wfopen(tmp.c_str(), L"wbx");
#else
    auto* out = std::fopen(tmp.c_str(), "wbx");
#endif
    if (!out) return false;
    const bool ok = std::fwrite(digest.data(), 1, digest.size(), out) == digest.size() &&
                    std::fwrite(data.data(), 1, data.size(), out) == data.size();
    std::error_code ec;
    if (!std::fclose(out) && ok) {
        fs::rename(tmp, cache, ec);
        if (!ec) return true;
    }
    fs::remove(tmp, ec);
    return false;
}

void parse(Index& file, const fs::path& path, View bytes) {
    const auto pdf = extract(bytes);
    if (pdf.status == Status::Ok) return extract_rows(file, path, pdf);
    std::string code = "invalid_pdf";
    if (pdf.status == Status::EncryptedUnsupported)
        code = "encrypted_pdf";
    else if (pdf.status == Status::Unsupported)
        code = "unsupported_pdf";
    else if (pdf.status == Status::LimitExceeded)
        code = "pdf_limit_exceeded";
    else if (bytes.starts_with("%PDF-") && bytes.rfind("%%EOF") == bytes.npos)
        code = "truncated_pdf";
    file.diagnostics.push_back({path, code});
}

std::vector<std::string> tokens(View text) {
    std::vector<std::string> terms;
    std::string token;
    for (unsigned char c : lower(text)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128)
            token += static_cast<char>(c);
        else if (!token.empty()) {
            terms.push_back(std::move(token));
            token.clear();
        }
    }
    if (!token.empty()) terms.push_back(std::move(token));
    return terms;
}

} // namespace

Index from_extraction(const fs::path& path, const Extraction& pdf) {
    Index file;
    if (pdf.status == Status::Ok && pdf.media_boxes.size() == pdf.pages.size())
        extract_rows(file, path, pdf);
    return file;
}

Index read_pdf(const fs::path& path) {
    Index file;
    if (auto bytes = read_file(path)) parse(file, path, *bytes);
    else file.diagnostics.push_back({path, "missing_or_unreadable_pdf"});
    return file;
}

namespace {
using Recent = std::map<std::string, Index>;
Index refresh_index(const Sources& sources, Recent* previous) {
    Recent next;
    Index out;
    Paths files;
    if (!sources.dropped_folder.empty()) gather(sources.dropped_folder, files, out);
    if (!sources.project_root.empty()) {
        if (!local_path(sources.project_root))
            out.diagnostics.push_back({sources.project_root, "unsafe_or_missing_directory"});
        else
            gather(sources.project_root / "datasheets", files, out);
    }
    const auto& dir = sources.cache_directory;
    std::error_code ec;
    bool persistent = !dir.empty() && local_path(dir) && fs::is_directory(dir, ec);
    for (const auto& root : {sources.dropped_folder, sources.project_root}) {
        if (!persistent || root.empty() || !local_path(root)) continue;
        const auto rel =
            fs::absolute(dir).lexically_normal().lexically_relative(fs::absolute(root).lexically_normal());
        if (!rel.empty() && *rel.begin() != "..") persistent = false;
    }
    if (!dir.empty() && !persistent) out.diagnostics.push_back({dir, "unsafe_or_missing_cache"});
    for (const auto& path : files) {
        const auto bytes = read_file(path);
        if (!bytes) {
            out.diagnostics.push_back({path, "unreadable_or_too_large"});
            continue;
        }
        const auto hash = input_sha256(*bytes);
        const auto cache = dir / ("rag-v2-" + hash + ".bin");
        Index file;
        if (next.contains(hash) || (previous && previous->contains(hash))) {
            file = next.contains(hash) ? next.at(hash) : std::move(previous->at(hash));
            for (auto& row : file.chunks) row.citation.pdf_path = path;
            for (auto& issue : file.diagnostics) issue.path = path;
            ++out.cache_hits;
        } else if (persistent && load_cache(file, cache, path, hash))
            ++out.cache_hits;
        else {
            ++out.parsed;
            parse(file, path, *bytes);
            if (persistent) {
                try {
                    if (!local_path(dir) || !save_cache(file, cache, hash)) throw BadCache{};
                } catch (BadCache) {
                    out.diagnostics.push_back({path, "cache_write_failed"});
                }
            }
        }
        if (previous) next.try_emplace(hash, file);
        for (auto& row : file.chunks) out.chunks.push_back(std::move(row));
        for (auto& issue : file.diagnostics) out.diagnostics.push_back(std::move(issue));
    }
    std::sort(out.diagnostics.begin(), out.diagnostics.end(), [](const auto& a, const auto& b) {
        return std::tie(a.path, a.page, a.code) < std::tie(b.path, b.page, b.code);
    });
    if (previous) *previous = std::move(next);
    return out;
}
} // namespace

Index scan(const Sources& sources) { return refresh_index(sources, nullptr); }

struct Watch::State {
    std::mutex mutex;
    std::condition_variable changed;
    bool stopped = false, requested = false;
    std::thread worker;
};

Watch::Watch(Sources sources, Publish publish, std::chrono::milliseconds interval)
    : state_(std::make_unique<State>()) {
    if (!publish) throw std::invalid_argument("Missing datasheet watch callback");
    state_->worker =
        std::thread([s = state_.get(), sources = std::move(sources), publish = std::move(publish), interval] {
            Recent recent;
            for (;;) {
                auto result = std::make_shared<Index>();
                try {
                    *result = refresh_index(sources, &recent);
                } catch (const fs::filesystem_error& e) {
                    result->diagnostics.push_back({e.path1(), "scan_failed"});
                }
                publish(result);
                std::unique_lock lock(s->mutex);
                s->changed.wait_for(lock, std::max(interval, std::chrono::milliseconds(100)),
                                    [s] { return s->stopped || s->requested; });
                if (s->stopped) break;
                s->requested = false;
            }
        });
}

void Watch::refresh() {
    {
        std::lock_guard lock(state_->mutex);
        state_->requested = true;
    }
    state_->changed.notify_one();
}

Watch::~Watch() {
    {
        std::lock_guard lock(state_->mutex);
        state_->stopped = true;
    }
    state_->changed.notify_one();
    state_->worker.join();
}

std::vector<Hit> query(const Index& index, const Query& q) {
    const auto mpn = normalize_mpn(q.mpn);
    if ((!q.mpn.empty() && mpn.empty()) || !q.limit) return {};
    const auto text_mpn = normalize_mpn(q.text);
    const auto pin = lower(q.pin);
    const auto words = tokens(q.text);
    if (words.empty() && mpn.empty() && q.pin.empty()) return {};
    const std::set<std::string> terms(words.begin(), words.end());
    struct Candidate {
        const Chunk* chunk;
        std::size_t length;
        std::map<std::string, unsigned> frequency;
        double score;
    };
    std::vector<Candidate> candidates;
    std::map<std::string, unsigned> documents;
    double total = 0;
    for (const auto& row : index.chunks) {
        if (!valid(row)) continue;
        const auto id = normalize_mpn(row.mpn.empty() ? utf8(row.citation.pdf_path.stem()) : row.mpn);
        if (!mpn.empty() && id != mpn) continue;
        if (!q.pin.empty() && (row.kind != Kind::Pin || pin != lower(row.pin_number))) continue;
        auto text = tokens(row.citation.excerpt);
        // Include the table's field names in search, never in the quotation.
        auto field = [&](std::initializer_list<const char*> labels) {
            for (auto label : labels) text.emplace_back(label);
        };
        switch (row.kind) {
        case Kind::Pin:
            field({"pin", "pinout"});
            break;
        case Kind::AbsoluteMaximum:
            field({"absolute", "maximum", "ratings", "max"});
            break;
        case Kind::ThetaJA:
            field({"thermal", "resistance", "theta", "ja", "thetaja"});
            break;
        case Kind::ThetaJC:
            field({"thermal", "resistance", "theta", "jc", "thetajc"});
            break;
        case Kind::LandPattern:
            field({"footprint", "land", "pattern"});
            break;
        case Kind::LayoutRule:
            field({"layout", "rules"});
            break;
        case Kind::Text:
            break;
        }
        Candidate c{&row, text.size(), {}, 0};
        for (const auto& word : text)
            if (terms.contains(word) && ++c.frequency[word] == 1) ++documents[word];
        if (!id.empty() && (terms.contains(lower(id)) || id == text_mpn)) c.score += 8;
        if (row.kind == Kind::Pin) {
            if (terms.contains(lower(row.name)) && (terms.size() == 1 || terms.contains("pin"))) c.score += 3;
            if (terms.contains(lower(row.pin_number)) && terms.contains("pin")) c.score += 6;
        }
        total += c.length;
        candidates.push_back(std::move(c));
    }
    const double count = static_cast<double>(candidates.size());
    // BM25 on the filtered corpus, k1 = 1.2, b = 0.75. Equal scores
    // retain deterministic source path, page and reading order.
    for (auto& c : candidates) {
        const double norm = 1.2 * (0.25 + 0.75 * c.length * count / std::max(1.0, total));
        for (const auto& [term, tf] : c.frequency) {
            const double df = documents.at(term);
            c.score += std::log1p((count - df + 0.5) / (df + 0.5)) * tf * 2.2 / (tf + norm);
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& a, const auto& b) { return a.score > b.score; });
    std::vector<Hit> hits;
    for (const auto& c : candidates) {
        if (hits.size() == q.limit || (!words.empty() && c.score == 0)) break;
        hits.push_back({*c.chunk, c.score});
    }
    return hits;
}

std::optional<ViewerCrop> compute_viewer_crop(const Chunk& row, double width, double height, double dpi) {
    width *= dpi;
    height *= dpi;
    constexpr auto cap = std::numeric_limits<int>::max();
    if (!valid(row) || !(dpi > 0 && width > 0 && height > 0 && width <= cap && height <= cap)) return {};
    const auto& a = row.citation;
    const auto& b = row.media_box;
    const auto x = [&](double v) { return (v - b[0]) / (b[2] - b[0]) * width; };
    const auto y = [&](double v) { return (b[3] - v) / (b[3] - b[1]) * height; };
    const ViewerCrop crop{static_cast<int>(std::floor(x(a.x0))), static_cast<int>(std::floor(y(a.y1))),
                          static_cast<int>(std::ceil(x(a.x1))), static_cast<int>(std::ceil(y(a.y0)))};
    if (crop.right <= crop.left || crop.bottom <= crop.top) return {};
    return crop;
}

Box Zoom::project(const CitationAnchor& a) const {
    return {(a.x0 - left) * scale, (top - a.y1) * scale,
            (a.x1 - left) * scale, (top - a.y0) * scale};
}

std::optional<Zoom> zoom_to(const Chunk& row, double width, double height) {
    if (!valid(row) || !(width >= 1 && height >= 1 && width <= 32768 && height <= 32768)) return {};
    const auto& a = row.citation;
    const double scale = std::min({8., .84 * width / (a.x1 - a.x0), .6 * height / (a.y1 - a.y0)});
    const Zoom zoom{scale, std::midpoint(a.x0, a.x1) - .5 * width / scale,
                    std::midpoint(a.y0, a.y1) + .5 * height / scale};
    if (!std::isfinite(zoom.left) || !std::isfinite(zoom.top)) return {};
    return zoom;
}

VerifiedPage resolve(const Index& index, const CitationAnchor& a, double width, double height, double dpi) {
    const auto it = std::find_if(index.chunks.begin(), index.chunks.end(),
                                 [&](const auto& row) { return row.citation == a; });
    if (it == index.chunks.end()) return {{}, 0, {}, "unknown_citation"};
    auto crop = compute_viewer_crop(*it, width, height, dpi);
    if (!crop) return {{}, 0, {}, "invalid_crop"};
    auto bytes = read_file(a.pdf_path);
    if (!bytes) return {{}, 0, {}, "missing_or_unreadable_pdf"};
    if (input_sha256(*bytes) != a.pdf_sha256) return {{}, 0, {}, "source_changed"};
    return {std::move(*bytes), a.page, crop, {}};
}

Index scan_selected(const std::vector<fs::path>& paths) {
    Index out;
    for (const auto& path : paths) {
        const auto bytes = read_file(path);
        if (!bytes) {
            out.diagnostics.push_back({path, "missing_or_unreadable_pdf"});
            continue;
        }
        ++out.parsed;
        parse(out, fs::absolute(path).lexically_normal(), *bytes);
    }
    return out;
}

} // namespace kr::datasheet_rag
