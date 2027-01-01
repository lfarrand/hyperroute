// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "ai_digitizer_pdf.hpp"
#include "gui_ai_worker.hpp"
#include <future>
#include <variant>

namespace kr {
class GuiSchematicEditor;
namespace gui_ai {

struct SheetTarget {
    std::string ref;
    std::vector<std::string> pins;
    bool operator==(const SheetTarget&) const = default;
};
SheetTarget sheet_target(const std::string&, const GuiSchematicEditor*, const std::filesystem::path& board);

class IndexEdit {
public:
    bool commit(const std::filesystem::path&, ai_memory::ProjectMemoryStore&, const ai_memory::BoardSnapshot&,
                const std::string& ref, const ai_vlm::PdfScan&, const ai_vlm::Digitization&);
    bool undo(const std::filesystem::path&, ai_memory::ProjectMemoryStore&);
    bool available() const { return before_.has_value(); }
private:
    std::optional<ai_memory::ProjectMemoryStore> before_;
    std::string after_;
};

struct DigitizerEditor {
    using Job = std::variant<ai_vlm::PdfScan, ai_vlm::Region, ai_vlm::Digitization>;
    std::shared_ptr<ai_vlm::PdfScan> page;
    ai_vlm::Region region{};
    ai_vlm::Digitization review;
    SheetTarget binding;
    IndexEdit edit;
    std::string notice;
    int page_number = 1, soa_limit_watts = 0;
    bool double_dpi = false;
    unsigned texture = 0;
    bool upload = false;
    std::atomic_bool cancel{false};
    std::future<Job> job;
    ~DigitizerEditor();
    void accept(Job);
    void poll();
    void start(VisionPack, bool detect);
    void open(const std::filesystem::path&, SheetTarget);
    bool draw(const std::filesystem::path&, ai_memory::ProjectMemoryStore&, const ai_memory::BoardSnapshot&,
              const SheetTarget&, const VisionPack&);
};
} // namespace gui_ai
} // namespace kr
