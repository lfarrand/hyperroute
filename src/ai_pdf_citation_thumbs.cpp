// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_pdf_citation_thumbs.hpp"
#include "kr/input_sha256.hpp"
#include "kr/native_pdf_datasheet.hpp"

#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <linux/openat2.h>
#include <memory>
#include <png.h>
#include <poppler-document.h>
#include <poppler-page-renderer.h>
#include <poppler-page.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace kr::ai_pdf {
namespace {
namespace fs = std::filesystem;
using Document = std::unique_ptr<poppler::document>;
using Page = std::unique_ptr<poppler::page>;
constexpr pdf_datasheet::Limits limits{};
constexpr double scale = 2;

std::string fold(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

struct File {
    int fd;
    ~File() {
        if (fd >= 0) close(fd);
    }
};

// Resolve even intermediate directories beneath the project. Hash and render
// one byte snapshot so replacement between validation and render is harmless.
std::optional<std::string> read_pdf(const fs::path& root, const fs::path& file) {
    File folder{open(root.c_str(), O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)};
    open_how how{};
    how.flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
    how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
    File pdf{static_cast<int>(syscall(SYS_openat2, folder.fd, file.c_str(), &how, sizeof(how)))};
    struct stat info{};
    if (fstat(pdf.fd, &info) != 0 || !S_ISREG(info.st_mode)) return {};
    if (info.st_size < 0 || static_cast<std::size_t>(info.st_size) > limits.max_file_bytes)
        return std::string{};
    std::string bytes(info.st_size, '\0');
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        auto n = read(pdf.fd, bytes.data() + offset, bytes.size() - offset);
        if (n <= 0) return std::string{};
        offset += n;
    }
    return bytes;
}

Document open_document(const std::string& bytes) {
    if (!bytes.starts_with("%PDF-")) return {};
    Document doc(poppler::document::load_from_raw_data(bytes.data(), static_cast<int>(bytes.size())));
    if (!doc || doc->is_locked() || doc->pages() <= 0 || std::size_t(doc->pages()) > limits.max_pages)
        return {};
    return doc;
}

struct Line {
    Box box;
    std::string text;
};
void extend(Box& b, Box other) {
    b.left = std::min(b.left, other.left);
    b.top = std::min(b.top, other.top);
    b.right = std::max(b.right, other.right);
    b.bottom = std::max(b.bottom, other.bottom);
}

std::vector<Line> lines(const poppler::page& page, Box bounds) {
    std::vector<Line> words, rows;
    for (const auto& word : page.text_list()) {
        auto r = word.bbox();
        Box b{std::max(0., r.left()), std::max(0., r.top()), std::min(bounds.right, r.right()),
              std::min(bounds.bottom, r.bottom())};
        auto text = word.text().to_utf8();
        if (b.left < b.right && b.top < b.bottom && !text.empty())
            words.push_back({b, {text.begin(), text.end()}});
    }
    std::ranges::sort(words, {}, [](const Line& w) { return std::pair{w.box.top, w.box.left}; });
    for (auto first = words.begin(); first != words.end();) {
        auto last = std::find_if(first + 1, words.end(), [&](const Line& w) {
            return w.box.top >= (first->box.top + first->box.bottom) * 0.5;
        });
        std::stable_sort(first, last, [](const Line& a, const Line& b) { return a.box.left < b.box.left; });
        Line row = *first;
        for (auto it = first + 1; it != last; ++it) {
            extend(row.box, it->box);
            row.text += " " + it->text;
        }
        rows.push_back(std::move(row));
        first = last;
    }
    return rows;
}

Kind classify(const std::string& title, bool electrical) {
    const auto s = fold(title);
    if (s.starts_with("figure ") || s.starts_with("fig.") || s.starts_with("layout "))
        return Kind::LayoutFigure;
    if (s.starts_with("pinout") || s.starts_with("pin configuration") || s.starts_with("pin assignment"))
        return Kind::Pinout;
    if (s.starts_with("table ") || s.starts_with("electrical characteristics") ||
        s.starts_with("absolute maximum") || s.starts_with("operating conditions"))
        return Kind::Table;
    if (electrical && s.find_first_of("0123456789") != s.npos) return Kind::ElectricalRow;
    return Kind::Text;
}

poppler::image render(const poppler::page& page, int x, int y, int w, int h, double zoom) {
    poppler::page_renderer renderer;
    renderer.set_image_format(poppler::image::format_rgb24);
    renderer.set_render_hint(poppler::page_renderer::text_antialiasing);
    return renderer.render_page(&page, 72 * zoom, 72 * zoom, x, y, w, h);
}

// Capture vector and raster artwork adjacent to the caption, bounded by
// neighbouring text. Keep the caption even if there is no separate artwork.
void include_ink(Box& box, const poppler::image& image, double top, double bottom) {
    for (int y = std::max(0, int(std::ceil(top))); y < std::min(image.height(), int(std::floor(bottom)));
         ++y) {
        const auto* row =
            reinterpret_cast<const unsigned char*>(image.const_data() + y * image.bytes_per_row());
        for (int x = 0; x < image.width(); ++x) {
            auto rgb = row + 3 * x;
            if (std::min({rgb[0], rgb[1], rgb[2]}) < 245)
                extend(box, {double(x), double(y), double(x + 1), double(y + 1)});
        }
    }
}

bool index_page(const poppler::page& page, int index, const fs::path& file, const std::string& sha,
                std::vector<Anchor>& anchors) {
    auto r = page.page_rect();
    Box bounds{0, 0, r.width(), r.height()};
    if (page.orientation() == poppler::page::landscape || page.orientation() == poppler::page::seascape)
        std::swap(bounds.right, bounds.bottom);
    if (!(bounds.right > 0 && bounds.bottom > 0 && bounds.right <= 4096 && bounds.bottom <= 4096 &&
          bounds.right * bounds.bottom <= 4000000))
        return false;
    auto add = [&](Kind k, Box b, const std::string& title, const std::string& content) {
        auto digest = input_sha256(sha + "\n" + std::to_string(index) + "\n" + content);
        anchors.push_back({file, sha, index, k, b, title, digest, content});
    };
    auto page_title = "Page " + std::to_string(index + 1);
    add(Kind::Page, bounds, page_title, page_title);
    auto rows = lines(page, bounds);
    std::optional<poppler::image> image;
    std::size_t electrical_end = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        auto kind = classify(row.text, i < electrical_end);
        Box box = row.box;
        std::string content = row.text;
        if (kind == Kind::Table || kind == Kind::Pinout) {
            const auto heading = fold(row.text);
            bool electrical = heading.find("electrical") != heading.npos ||
                              heading.find("absolute maximum") != heading.npos ||
                              heading.find("operating conditions") != heading.npos;
            for (auto j = i + 1; j < rows.size() && classify(rows[j].text, false) == Kind::Text; ++j) {
                if (rows[j].box.top - box.bottom > 36) break;
                if (electrical) electrical_end = j + 1;
                extend(box, rows[j].box);
                content += "\n" + rows[j].text;
            }
        }
        if (kind == Kind::LayoutFigure || kind == Kind::Pinout) {
            if (!image)
                image = render(page, 0, 0, int(std::ceil(bounds.right)), int(std::ceil(bounds.bottom)), 1);
            if (!image->is_valid()) return false;
            include_ink(box, *image, i ? rows[i - 1].box.bottom : 0,
                        i + 1 < rows.size() ? rows[i + 1].box.top : bounds.bottom);
            box.right = std::min(bounds.right, box.right);
            box.bottom = std::min(bounds.bottom, box.bottom);
        }
        add(kind, box, row.text, content);
    }
    return true;
}

bool encode(Thumbnail& t) {
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    img.width = t.width;
    img.height = t.height;
    img.format = PNG_FORMAT_RGBA;
    size_t size = 0;
    if (!png_image_write_to_memory(&img, nullptr, &size, 0, t.rgba.data(), 0, nullptr)) return false;
    t.png.resize(size);
    if (!png_image_write_to_memory(&img, t.png.data(), &size, 0, t.rgba.data(), 0, nullptr)) return false;
    t.png.resize(size);
    return true;
}

Thumbnail failure(std::string diagnostic) {
    Thumbnail result;
    result.diagnostic = std::move(diagnostic);
    return result;
}
} // namespace

Library::Library(const fs::path& folder) : root_(fs::canonical(folder)) {
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(root_))
        if (fs::is_regular_file(entry.symlink_status()) && fold(entry.path().extension().string()) == ".pdf")
            files.push_back(entry.path().lexically_relative(root_));
    std::ranges::sort(files);
    for (const auto& file : files) {
        auto bytes = read_pdf(root_, file);
        auto doc = bytes ? open_document(*bytes) : Document{};
        const auto start = anchors_.size();
        if (doc) {
            auto sha = input_sha256(*bytes);
            for (int i = 0; i < doc->pages(); ++i) {
                Page page(doc->create_page(i));
                if (!page || !index_page(*page, i, file, sha, anchors_)) {
                    anchors_.resize(start);
                    break;
                }
            }
        }
        if (start == anchors_.size()) rejected_.push_back(file);
    }
}

std::optional<Anchor> Library::resolve(std::string_view query, std::optional<Kind> kind) const {
    auto needle = fold(std::string(query));
    const Anchor* best = nullptr;
    for (const auto& a : anchors_) {
        if (needle.empty() || (kind && *kind != a.kind)) continue;
        if (fold(a.section_title) == needle) return a;
        auto text = fold(a.content);
        if (text == needle) return a;
        if (text.find(needle) != text.npos && (!best || text.size() < best->content.size())) best = &a;
    }
    if (best) return *best;
    return {};
}

Thumbnail Library::click(const Anchor& chip) const {
    if (std::ranges::find(anchors_, chip) == anchors_.end()) return failure("stale_or_modified_pdf");
    auto bytes = read_pdf(root_, chip.relative_file);
    if (!bytes) return failure("missing_pdf");
    if (input_sha256(*bytes) != chip.pdf_sha256) return failure("stale_or_modified_pdf");
    auto doc = open_document(*bytes);
    Page page(doc ? doc->create_page(chip.page_index) : nullptr);
    if (!page) return failure("render_failed");
    const auto b = chip.bbox_pt;
    int x = int(std::floor(scale * b.left)), y = int(std::floor(scale * b.top));
    Thumbnail out;
    out.width = int(std::ceil(scale * b.right)) - x;
    out.height = int(std::ceil(scale * b.bottom)) - y;
    auto image = render(*page, x, y, out.width, out.height, scale);
    if (!image.is_valid() || image.width() != out.width || image.height() != out.height)
        return failure("render_failed");
    out.rgba.reserve(out.width * out.height * 4);
    for (int j = 0; j < out.height; ++j) {
        auto row = reinterpret_cast<const std::uint8_t*>(image.const_data() + j * image.bytes_per_row());
        for (int i = 0; i < out.width; ++i) {
            auto rgb = row + 3 * i;
            if (i == 0 || j == 0 || i == out.width - 1 || j == out.height - 1)
                out.rgba.insert(out.rgba.end(), {255, 176, 0, 255});
            else
                out.rgba.insert(out.rgba.end(), {rgb[0], rgb[1], rgb[2], 255});
        }
    }
    if (!encode(out)) return failure("png_failed");
    return out;
}
} // namespace kr::ai_pdf
