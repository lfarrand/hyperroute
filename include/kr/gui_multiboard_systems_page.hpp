// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_view_3d.hpp"
#include "kr/gui_theme.hpp"
#include "kr/multiboard_eco_prop.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

class GuiMultiboardSystemsPage {
public:
    enum class Revision { Current, Drifted, Missing };
    enum class Badge { Pass, Fail, Unassessed };
    enum class Camera { Iso, Top, Front, Side };

    struct Board {
        std::string id, file, variant, expected_sha256, live_sha256;
        Revision revision = Revision::Missing;
        std::size_t connectors = 0, findings = 0;
    };
    struct Mate {
        std::string id, kind, a, b;
        Badge badge = Badge::Unassessed;
        double low_mm = 0, high_mm = 0, engagement_mm = 0, lateral_mm = 0;
        double face_deg = 0, key_deg = 0, pin1_deg = 0, gap_mm = 0, margin_mm = 0;
        std::vector<std::string> findings;
    };
    struct Contact {
        multiboard_eco::Endpoint endpoint;
        std::string path, role, rail;
        std::optional<double> voltage;
    };
    struct Connection {
        std::string mate;
        Contact a, b;
        std::vector<std::string> findings;
    };
    using OpenBoard = std::function<void(const std::filesystem::path&, const Board&)>;
    using Status = multiboard_eco::Status;

    // Throws for invalid manifests or unsafe paths. A missing board remains in the roster.
    // Reload replaces the entire workspace, including any in-memory ECOs.
    void load(const std::filesystem::path& directory);
    bool open_board(const std::string& id, const OpenBoard& open) const;
    const auto& roster() const { return roster_; }
    const auto& mates() const { return mates_; }
    const auto& continuity() const { return continuity_; }
    const auto& diagnostic() const { return diagnostic_; }
    const auto& assembly() const { return assembly_; }
    AssemblyFrame frame() const;
    void set_spread(double percent);
    void set_camera(Camera camera);
    void set_group(AssemblyGroup group, bool visible, double opacity);
    void set_cutaway(bool enabled);

    // Edits target physical row positions (1-based). Apply and undo publish to the
    // workspace snapshot only. Board files and their manifest digests stay untouched.
    const auto& system() const { return system_; }
    const multiboard_eco::Signal& signal(const Contact& contact) const;
    const auto& preview() const { return preview_; }
    bool can_undo() const { return applied_.has_value(); }
    Status preview_eco(const std::vector<multiboard_eco::Edit>& edits);
    Status apply_eco(bool confirmed);
    Status undo_eco();

private:
    friend struct MultiboardPageLoader;
#ifdef KR_HAS_IMGUI
    friend void draw_multiboard_systems_page(GuiMultiboardSystemsPage&, const GuiThemeTokens&, const OpenBoard&);
#endif
    bool fresh();
    std::filesystem::path directory_;
    std::map<std::filesystem::path, std::string> digests_;
    std::vector<Board> roster_;
    std::vector<Mate> mates_;
    std::vector<Connection> continuity_;
    std::optional<AssemblyView3dController> assembly_;
    std::set<std::pair<std::string, std::string>> collisions_;
    multiboard_eco::System system_;
    std::optional<multiboard_eco::Preview> preview_, applied_;
    std::string diagnostic_, proposed_net_, message_;
    [[maybe_unused]] std::size_t selected_ = 0;
    std::optional<std::size_t> swap_with_;
};

#ifdef KR_HAS_IMGUI
void draw_multiboard_systems_page(GuiMultiboardSystemsPage& page, const GuiThemeTokens& theme,
                                  const GuiMultiboardSystemsPage::OpenBoard& open = {});
#endif

} // namespace kr
