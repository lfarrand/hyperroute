// SPDX-License-Identifier: AGPL-3.0-or-later
#include "gui_datasheet_digitizer.hpp"
#include "gui_dialogs.hpp"
#include "gui_runner.hpp"
#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/input_sha256.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <fstream>
#if defined(__APPLE__) && defined(__BLOCKS__)
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION
#endif
#include <GLFW/glfw3.h>
#endif

namespace kr::gui_ai {
namespace fs = std::filesystem;
using namespace ai_vlm;
using namespace ai_memory;

SheetTarget sheet_target(const std::string& ref, const GuiSchematicEditor* editor, const fs::path& board) {
    SheetTarget target{ref, {}};
    if (!editor || editor->path() != fs::path(board).replace_extension(".kicad_sch")) return target;
    for (const auto& symbol : editor->netlist().components) {
        if (symbol.reference != ref || symbol.dnp || symbol.exclude_from_bom) continue;
        for (const auto& pin : symbol.pins) target.pins.push_back(pin.number);
    }
    std::ranges::sort(target.pins);
    return target;
}

namespace {
bool current(const fs::path& root, const ProjectMemoryStore& store) {
    ProjectMemoryStore disk(root);
    if (fs::exists(root / ".hyperroute-memory.json")) disk.reload();
    return disk.json() == store.json();
}
} // namespace

bool IndexEdit::commit(const fs::path& root, ProjectMemoryStore& memory, const BoardSnapshot& board,
                       const std::string& ref, const PdfScan& scan, const Digitization& review) {
    // Stage the full change before publication. Never create an empty sheet
    // or replace evidence for a different package or manufacturer.
    if (!review.confirmed() || !current(root, memory) || !board.parts.contains(ref)) return false;
    const auto& part = board.parts.at(ref);
    const auto id = "pdf-" + scan.sha256;
    auto sheet = memory.datasheet(id).value_or(DatasheetSpec{});
    if (sheet.filename.empty()) {
        if (auto existing = memory.datasheet("bom-" + input_sha256(scan.sha256 + part.mpn))) sheet = *existing;
        else {
            sheet.filename = scan.sha256 + ".pdf";
            sheet.pdf_sha256 = scan.sha256;
            sheet.page_count = static_cast<int>(scan.pages);
            sheet.mpn = part.mpn;
            sheet.package = part.package;
            sheet.manufacturer = part.manufacturer.empty() ? "Unspecified" : part.manufacturer;
        }
    }
    if (sheet.mpn != part.mpn || sheet.pdf_sha256 != scan.sha256 ||
        !review.commit_to_datasheet_index(sheet) || !bom_datasheet::local_path(scan.source)) return false;
    const auto target = root / (scan.sha256 + ".pdf");
    const auto size = fs::file_size(scan.source);
    if (size > (128u << 20)) return false;
    std::string bytes(size, 0);
    std::ifstream file(scan.source, std::ios::binary);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(size)) || file.peek() != EOF ||
        input_sha256(bytes) != scan.sha256) return false;
    if (!fs::exists(target)) fs::copy_file(scan.source, target);
    auto next = memory;
    if (!next.ingest(id, std::move(sheet)).empty()) return false;
    const auto result = next.query(board, {});
    if (!result.bindings.contains(id) || std::ranges::find(result.bindings.at(id), ref) == result.bindings.at(id).end())
        return false;
    auto digest = input_sha256(next.json());
    next.save();
    before_ = std::move(memory);
    memory = std::move(next);
    after_ = std::move(digest);
    return true;
}

bool IndexEdit::undo(const fs::path& root, ProjectMemoryStore& memory) {
    if (!before_ || input_sha256(memory.json()) != after_ || !current(root, memory)) return false;
    before_->save();
    memory = std::move(*before_);
    before_.reset();
    return true;
}

DigitizerEditor::~DigitizerEditor() {
    cancel = true;
#if defined(__APPLE__) && defined(__BLOCKS__)
    if (texture && glfwGetCurrentContext()) glDeleteTextures(1, &texture);
#endif
}

void DigitizerEditor::accept(Job result) {
    review = {};
    notice.clear();
    if (auto scan = std::get_if<PdfScan>(&result)) {
        page = std::make_shared<PdfScan>(std::move(*scan));
        region = {page->heading.value_or(RegionKind::Pinout), page->ink};
        upload = true;
    } else if (auto found = std::get_if<Region>(&result)) region = *found;
    else {
        review = std::move(std::get<Digitization>(result));
        if (review.status() == DigitizeStatus::Unassessed)
            notice = "unassessed: " + review.unassessed_reason();
    }
}

void DigitizerEditor::poll() {
    if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        auto result = job.get();
        if (!cancel) accept(std::move(result));
        else notice = "unassessed: cancelled";
    } catch (const std::exception& e) {
        notice = std::string("unassessed: ") + e.what();
    }
}

void DigitizerEditor::open(const fs::path& path, SheetTarget target) {
    cancel = false;
    binding = std::move(target);
    auto source = path;
    page.reset();
    review = {};
    job = std::async(std::launch::async, [path = std::move(source), n = page_number, dpi = double_dpi ? 600 : 300]() -> Job {
        return scan_page(path, n, dpi);
    });
}

void DigitizerEditor::start(VisionPack pack, bool detect) {
    cancel = false;
    review = {};
    Target target{};
    target.kind = region.kind;
    if (target.kind == RegionKind::SafeOperatingArea) target.soa_limit_watts = soa_limit_watts;
    if (!detect && (target.kind == RegionKind::BallMap || target.kind == RegionKind::Pinout)) {
        target.symbol_pins = binding.pins;
        target.symbol_pin_count = target.symbol_pins.size();
        if (!target.symbol_pin_count) {
            notice = "unassessed: open the matching schematic with the selected symbol.";
            return;
        }
        if (target.symbol_pin_count > 80) pack.model.context_size = 24576;
    }
    job = std::async(std::launch::async, [this, pack, detect, target, snapshot = page, box = region.box]() -> Job {
        auto stream = pack.open(cancel);
        if (detect) return locate(*snapshot, stream, cancel);
        return transcribe(*snapshot, box, target, stream, cancel);
    });
}

namespace {
void coordinates(const PdfScan& page, OverlayBox box) {
    const auto right = [](unsigned n, unsigned size) { return (n * 1ULL * size + 999999) / 1000000; };
    ImGui::TextWrapped("Page %u / %u, %u dpi. Box in millionths [%u %u %u %u]. Pixels [%llu %llu %llu %llu].",
        page.page + 1, page.pages, page.dpi, box.left, box.top, box.right, box.bottom,
        box.left * 1ULL * page.width / 1000000, box.top * 1ULL * page.height / 1000000,
        right(box.right, page.width), right(box.bottom, page.height));
}

bool show_page(DigitizerEditor& editor) {
    const auto& p = *editor.page;
#if defined(__APPLE__) && defined(__BLOCKS__)
    if (editor.upload && ImGui::GetIO().BackendRendererUserData && glfwGetCurrentContext()) {
        GLint previous = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        if (!editor.texture) glGenTextures(1, &editor.texture);
        glBindTexture(GL_TEXTURE_2D, editor.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        std::vector<unsigned> pixels;
        pixels.reserve(p.pixels.size());
        for (const auto g : p.pixels) pixels.push_back(0xff000000u + g * 0x010101u);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, int(p.width), int(p.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        editor.upload = glGetError() != GL_NO_ERROR;
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
    }
#endif
    const auto origin = ImGui::GetCursorScreenPos();
    const auto& b = editor.region.box;
    const bool zoom = !editor.review.cells().empty();
    const OverlayBox view = zoom ? b : OverlayBox{p.page, 0, 0, 1000000, 1000000};
    const auto dx = float(view.right - view.left), dy = float(view.bottom - view.top);
    const float w = std::max(1.f, std::min(ImGui::GetContentRegionAvail().x,
        ImGui::GetWindowHeight() * 0.65f * p.width / p.height * dx / dy));
    const ImVec2 size{w, w * p.height / p.width * dy / dx};
    auto point = [&](unsigned x, unsigned y) {
        return ImVec2{origin.x + (x - view.left) * size.x / dx, origin.y + (y - view.top) * size.y / dy};
    };
    auto list = ImGui::GetWindowDrawList();
    if (editor.upload || !editor.texture) return false;
    ImGui::InvisibleButton("PDF image", size);
    if (!zoom && ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
        const auto& io = ImGui::GetIO();
        const auto edge = [](float v, float first, float extent) {
            return unsigned(std::clamp((v - first) / extent, 0.f, 1.f) * 1000000.f);
        };
        const auto a = io.MouseClickedPos[0], z = io.MousePos;
        const auto l = edge(std::min(a.x, z.x), origin.x, size.x);
        const auto r = edge(std::max(a.x, z.x), origin.x, size.x);
        const auto t = edge(std::min(a.y, z.y), origin.y, size.y);
        const auto bottom = edge(std::max(a.y, z.y), origin.y, size.y);
        if (l < r && t < bottom) editor.region.box = {p.page, l, t, r, bottom};
    }
    list->AddImage(editor.texture, origin, {origin.x + size.x, origin.y + size.y},
                   {view.left / 1e6f, view.top / 1e6f}, {view.right / 1e6f, view.bottom / 1e6f});
    list->AddRect(point(b.left, b.top), point(b.right, b.bottom), IM_COL32(45, 152, 245, 255));
    constexpr ImU32 colors[] = {IM_COL32(242,165,0,255), IM_COL32(0,160,94,255),
                               IM_COL32(32,120,255,255), IM_COL32(220,42,56,255)};
    int i = 0;
    for (const auto& c : editor.review.cells()) {
        const auto top = point(c.box.left, c.box.top);
        list->AddRect(top, point(c.box.right, c.box.bottom), colors[int(c.state)]);
        list->AddText(top, IM_COL32_WHITE, std::to_string(++i).c_str());
    }
    return true;
}
} // namespace

bool DigitizerEditor::draw(const fs::path& root, ProjectMemoryStore& memory, const BoardSnapshot& board,
                           const SheetTarget& selected, const VisionPack& pack) try {
    poll();
    if (!ImGui::CollapsingHeader("Digitize local datasheet")) return false;
    if (job.valid()) {
        if (ImGui::Button("Cancel PDF analysis")) cancel = true;
        return false;
    }
    if (!notice.empty()) ImGui::TextWrapped("%s", notice.c_str());
    if (edit.available() && ImGui::Button("Undo datasheet commit")) {
        if (!edit.undo(root, memory)) notice = "Index changed. Undo blocked.";
        else { notice = "Commit undone."; return true; }
    }
    if (selected.ref.empty() || !board.parts.contains(selected.ref) || !board.parts.at(selected.ref).fitted) {
        ImGui::TextWrapped("Select one fitted component.");
        return false;
    }
    ImGui::TextWrapped("Target %s / %s", selected.ref.c_str(), board.parts.at(selected.ref).mpn.c_str());
    ImGui::InputInt("PDF page", &page_number);
    ImGui::Checkbox("200% (600 dpi) instead of 100% (300 dpi)", &double_dpi);
    if (ImGui::Button("Open PDF page...")) {
        std::string file;
        if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Local datasheet", "PDF (*.pdf)", {}, file))
            open(gui_path(file), selected);
    }
    if (!page || binding != selected) return false;
    if (page->page + 1 != unsigned(page_number) || page->dpi != (double_dpi ? 600u : 300u)) {
        if (ImGui::Button("Render selected page")) open(page->source, selected);
        return false;
    }
    ImGui::TextWrapped("%s", gui_path_text(page->source.filename()).c_str());
    if (ImGui::Button("Find region")) {
        start(pack, true);
        return false;
    }
    auto& b = region.box;
    int edges[] = {int(b.left), int(b.top), int(b.right), int(b.bottom)};
    int kind = int(region.kind);
    if (ImGui::Combo("Region", &kind, "Pin table\0BGA\0Absolute maximum\0DC bias\0Derating\0Efficiency\0SOA\0")) {
        region.kind = RegionKind(kind);
        review = {};
    }
    if (ImGui::InputInt4("L T R B", edges) && edges[0] >= 0 && edges[1] >= 0 &&
        edges[0] < edges[2] && edges[1] < edges[3] && edges[2] <= 1000000 && edges[3] <= 1000000) {
        b = {page->page, unsigned(edges[0]), unsigned(edges[1]), unsigned(edges[2]), unsigned(edges[3])};
        review = {};
    }
    if (region.kind == RegionKind::SafeOperatingArea &&
        ImGui::InputInt("SOA power limit in W (0 to omit)", &soa_limit_watts)) review = {};
    coordinates(*page, b);
    if (review.cells().empty()) ImGui::TextWrapped("Drag over the page to select a crop.");
    else if (ImGui::Button("Change crop and clear decisions")) review = {};
    const bool visible = show_page(*this);
    if (!visible) ImGui::TextWrapped("Page preview unavailable. Commit disabled.");
    if (ImGui::Button("Read crop")) start(pack, false);
    if (review.cells().empty()) return false;
    if (!review.error().empty()) ImGui::TextWrapped("Refused: %s", review.error().c_str());
    for (const auto& warning : review.warnings()) ImGui::TextWrapped("%s", warning.c_str());
    int row = 0;
    for (const auto& ids : review.rows()) {
        std::string label = "Row " + std::to_string(++row);
        for (auto i : ids) label += "   #" + std::to_string(i + 1);
        ImGui::TextUnformatted(label.c_str());
    }
    constexpr const char* states[] = {"Pending", "Confirmed", "Edited, confirm again", "Rejected"};
    int i = 0;
    for (const auto& c : review.cells()) {
        ImGui::PushID(i);
        auto text = c.text;
        ImGui::Text("#%d   %d%%   %s", i + 1, c.confidence, states[int(c.state)]);
        coordinates(*page, c.box);
        if (ImGui::InputText("Value", &text) && !review.review(i, ConfirmationState::UserEdited, text))
            review.review(i, ConfirmationState::Rejected);
        if (ImGui::Button("Confirm")) review.review(i, ConfirmationState::UserConfirmed);
        ImGui::SameLine();
        if (ImGui::Button("Reject")) review.review(i, ConfirmationState::Rejected);
        ImGui::PopID();
        ++i;
    }
    ImGui::BeginDisabled(!visible || !review.confirmed());
    const bool save = ImGui::Button("Commit confirmed region");
    ImGui::EndDisabled();
    if (save) {
        if (!edit.commit(root, memory, board, selected.ref, *page, review)) notice = "Source or binding invalid.";
        else { review = {}; notice = "Region saved."; return true; }
    }
    return false;
} catch (const std::exception& e) {
    notice = std::string("Cannot update datasheet. ") + e.what();
    return false;
}
} // namespace kr::gui_ai
