// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_visual_lasso.hpp"

#include "board_shapes.hpp"
#include "imgui.h"
#include "kr/input_sha256.hpp"
#include "kr/thermal_dc.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr::gui_ai {
using namespace ai_vlm;
using namespace std::chrono_literals;
namespace {
using Kind = EntityKind;

Shape millimetres(Shape s) {
    s.a = s.a * .001;
    s.b = s.b * .001;
    s.r *= .001;
    for (auto& p : s.pts) p = p * .001;
    for (auto& hole : s.holes) hole = millimetres(std::move(hole));
    return s;
}

Vec2 point(schematic::Point p) { return {p.x, p.y}; }
ImVec2 pixel(Vec2 p) { return {static_cast<float>(p.x), static_cast<float>(p.y)}; }

std::uint64_t bit(std::size_t layer) {
    return layer < 64 ? std::uint64_t{1} << layer : 0;
}

bool flag(const KiCadSExpr* node, std::string_view name) {
    return node && (node->find(name) || std::any_of(node->items.begin(), node->items.end(),
        [&](const auto& item) { return item.atom == name; }));
}

// Require ground under both ends and a gap between two real fill edges.
// A single boundary, a tangent or a seam in continuous fill proves no gap.
std::optional<Shape> return_gap(const Shape& trace, const std::vector<Shape>& ground,
                                const std::atomic_bool& cancel) {
    const auto direction = trace.b - trace.a;
    auto covered = [&](Vec2 p) {
        return std::any_of(ground.begin(), ground.end(), [&](const auto& fill) {
            return point_in_polygon(p, fill.pts);
        });
    };
    if (!covered(trace.a) || !covered(trace.b)) return {};
    std::map<double, Shape> edges;
    for (const auto& fill : ground) {
        auto a = fill.pts.back();
        for (auto b : fill.pts) {
            if (cancel) return {};
            const double det = cross(direction, b - a);
            if (det != 0) {
                const auto t = cross(a - trace.a, b - a) / det;
                const auto u = cross(a - trace.a, direction) / det;
                if (0 < t && t < 1 && 0 < u && u < 1) edges.emplace(t, Shape::capsule(a, b, 0));
            }
            a = b;
        }
    }
    for (auto it = edges.begin(); it != edges.end(); ++it) {
        auto next = std::next(it);
        if (next != edges.end() && !covered(trace.a + direction * ((it->first + next->first) / 2)))
            return it->second;
    }
    return {};
}

// Use the same stroke font as the schematic and board surface renderer.
// Do not use an estimated text box to prove a collision.
std::vector<Shape> lettering(const KiCadSExpr& n, const KiCadFootprint* fp, bool& polarity) {
    const auto* at = n.find("at");
    const auto* effects = n.find("effects");
    if (!at || !effects || flag(&n, "hide") || flag(effects, "hide")) return {};
    auto value = n.atom_at(n.head() == "gr_text" ? 1 : 2);
    if (fp && (value == "${REFERENCE}" || value == "%R")) value = fp->reference;
    if (fp && (value == "${VALUE}" || value == "%V")) value = fp->value;
    const auto style = drawing_text_style(n, "", false);
    if (!style.face.empty() && style.face != "KiCad Font") return {};
    polarity = value == "+" || value == "-";
    const auto* j = effects->find("justify");
    const double x = flag(j, "left") ? 0 : flag(j, "right") ? 1 : .5;
    const double y = flag(j, "top") ? 0 : flag(j, "bottom") ? 1 : .5;
    Vec2 origin{at->number_at(1), at->number_at(2)};
    if (fp) origin = fp->position_um * .001 + rotate(origin, -fp->rotation_deg);
    const double angle = at->size() > 3 ? at->number_at(3) : 0;
    schematic::Sheet sheet;
    sheet.texts.push_back({schematic::Ink::Label, {}, value, style.height, false, x, y, style});
    std::vector<DrawingBounds> bounds;
    std::vector<schematic::Stroke> strokes;
    audit_sheet(sheet, bounds, &strokes);
    std::vector<Shape> marks;
    for (const auto& stroke : strokes)
        marks.push_back(Shape::capsule(origin + rotate(point(stroke.points.at(0)), -angle),
                                      origin + rotate(point(stroke.points.at(1)), -angle), stroke.width / 2));
    return marks;
}
} // namespace

LassoCanvas surface(ViewKind view, std::string revision, Vec2 origin, Vec2 size, Vec2 centre,
                    double zoom, double dpi, std::uint64_t mask, bool bottom) {
    const auto extent = [dpi](double n) {
        if (!(n * dpi >= 1 && n * dpi <= 131072)) throw std::invalid_argument("Invalid canvas size");
        return static_cast<std::uint32_t>(std::ceil(n * dpi));
    };
    const auto w = extent(size.x), h = extent(size.y);
    auto low = centre - size * (.5 / zoom);
    if (bottom) low.y = centre.y + (size.y * .5 - h / dpi) / zoom;
    return {{w, h, {}, view, std::move(revision), mask, {low.x, low.y, zoom * dpi, !bottom}}, origin, dpi};
}

void Selection::add(Kind kind, Shape shape, std::uint64_t mask, std::string ref, std::string net,
                    std::string pin, std::string value, std::optional<Vec2> pad, double clearance,
                    std::optional<double> temperature) {
    Entity e{kind, std::move(shape), mask, std::move(ref), std::move(net), std::move(pin),
             std::move(value), pad, clearance, temperature};
    if (!scope_entity(e, crop)) return;
    if (!e.net_name.empty()) e.net_index = nets.try_emplace(e.net_name, static_cast<int>(nets.size())).first->second;
    manifest.entities.push_back(std::move(e));
}

void Selection::board(const GuiPcb& pcb, const KiCadDesignRules& rules, const GuiLayerFilter* filter,
                      const std::atomic_bool& cancel) {
    const auto& b = pcb.board();
    layers = b.copper_layer_names();
    if (layers.empty() || layers.size() > 64) throw std::invalid_argument("Check the copper stack");
    auto rule = [&](const std::string& name) {
        double gap = 200;
        for (const auto& id : rules.net_classes_for_net(name)) {
            const auto* c = rules.find_net_class(id);
            if (c && c->clearance_um) {
                gap = *c->clearance_um;
                break;
            }
        }
        return std::max(gap, rules.board_rules.min_clearance_um.value_or(0)) / 1000;
    };
    using enum GuiPcbKind;
    for (auto id : pcb.draw_order()) {
        if (cancel) return;
        const auto& obj = pcb.object(id);
        std::uint64_t mask = 0;
        for (auto layer : obj.layers) mask |= bit(layer);
        if (!(mask & crop.layer_mask)) continue;
        auto shape = millimetres(obj.shape);
        const auto i = obj.index;
        if (obj.kind == Part && (!filter || filter->show_parts)) {
            const auto& fp = b.footprints[i];
            add(Kind::Component, shape, mask, fp.reference, {}, {}, fp.value);
        } else if (obj.kind == Pad && (!filter || filter->show_pads)) {
            const auto& fp = b.footprints[i];
            const auto& p = fp.pads[obj.pad];
            if (auto hole = p.hole_shape_world()) shape.holes.push_back(millimetres(*hole));
            auto gap = rule(p.net_name);
            if (auto local = p.effective_clearance_um(fp)) gap = std::max(gap, *local / 1000);
            add(Kind::Pad, shape, mask, fp.reference, p.net_name, p.pad_number, fp.value,
                p.position_um * .001, gap);
        } else if (obj.kind == Segment || obj.kind == Arc) {
            const auto& name = obj.kind == Segment ? b.segments[i].net_name : b.arcs[i].net_name;
            add(Kind::Segment, shape, mask, {}, name, {}, {}, {}, rule(name));
        } else if (obj.kind == Via && (!filter || filter->show_vias)) {
            const auto& via = b.vias[i];
            if (via.drill_um > 0) shape.holes.push_back(Shape::circle(shape.a, via.drill_um / 2000));
            add(Kind::Via, shape, mask, {}, via.net_name, {}, {}, {}, rule(via.net_name));
        }
    }
    auto silk = [&](const KiCadSExpr& root, const KiCadFootprint* fp) {
        for (const auto& n : root.items) {
            if (cancel) return;
            const auto* l = n.find("layer");
            if (!l || (l->atom_at(1) != "F.SilkS" && l->atom_at(1) != "B.SilkS")) continue;
            const auto mask = bit(l->atom_at(1) == "F.SilkS" ? 0 : layers.size() - 1);
            const auto ref = fp ? fp->reference : "";
            if (n.head() == "gr_text" || n.head() == "fp_text" || n.head() == "property") {
                bool polarity = false;
                const auto marks = lettering(n, fp, polarity);
                for (auto& mark : marks) add(polarity ? Kind::Polarity : Kind::Silkscreen, mark, mask, ref);
            } else {
                std::vector<Shape> shapes;
                if (detail::copper_graphic_shapes(n, fp, shapes))
                    for (auto& mark : shapes) add(Kind::Silkscreen, millimetres(mark), mask, ref);
            }
        }
    };
    silk(b.root, nullptr);
    for (const auto& fp : b.footprints) {
        if (cancel) return;
        silk(b.root.items.at(fp.top_level_index), &fp);
    }

    // Use saved fill edges on the adjacent GND layer. Never use the
    // intended outline of an unfilled zone as a return conductor.
    if (filter && !filter->show_pours) return;
    std::map<std::size_t, std::vector<Shape>> ground;
    for (const auto& zone : b.zones) for (const auto& fill : zone.filled_polygons) {
        if (cancel) return;
        auto it = std::find(layers.begin(), layers.end(), fill.layer);
        if (it == layers.end() || fill.pts_um.size() < 3) continue;
        const auto layer = static_cast<std::size_t>(it - layers.begin());
        if (!(crop.layer_mask & bit(layer))) continue;
        auto polygon = millimetres(Shape::polygon(fill.pts_um));
        add(Kind::Pour, polygon, bit(layer), {}, zone.net_name);
        if (zone.net_name == "GND") ground[layer].push_back(std::move(polygon));
    }
    auto& entities = manifest.entities;
    const auto count = entities.size();
    for (const auto& [layer, fills] : ground) {
        const auto signals = (layer ? bit(layer - 1) : 0) | (layer + 1 < layers.size() ? bit(layer + 1) : 0);
        for (std::size_t i = 0; i < count; ++i) {
            if (cancel) return;
            const auto& e = entities[i];
            if (e.kind != Kind::Segment || e.net_name == "GND" || !(e.layer_mask & signals)) continue;
            auto edge = return_gap(e.shape_mm, fills, cancel);
            if (!edge) continue;
            const auto before = entities.size();
            add(Kind::SplitPlane, *edge, e.layer_mask, {}, "GND", {}, layers[layer]);
            if (entities.size() > before) entities.back().crossing_trace = i;
        }
    }
}

void Selection::sheet(const schematic::Sheet& sheet, const ExtractedSchematicNetlist& list) {
    layers = {sheet.path};
    std::map<std::pair<std::string, std::string>, std::string> names;
    for (const auto& net : list.nets) for (const auto& pin : net.nodes) names[pin] = net.name;
    for (const auto& pin : sheet.pins) {
        const auto p = point(pin.contact);
        add(Kind::Pin, Shape::circle(p, .25), 1, pin.reference, names[{pin.reference, pin.number}],
            pin.number, pin.electrical_type, p);
    }
    std::vector<schematic::Stroke> labels;
    std::vector<DrawingBounds> bounds;
    audit_sheet(sheet, bounds, &labels);
    auto draw = [&](const auto& stroke) {
        if (stroke.radius > 0 && !stroke.points.empty()) {
            const auto centre = point(stroke.points.front());
            if (stroke.start == stroke.end) {
                auto disc = Shape::circle(centre, stroke.radius + stroke.width / 2);
                if (stroke.fill == schematic::Fill::None && stroke.radius > stroke.width / 2)
                    disc.holes.push_back(Shape::circle(centre, stroke.radius - stroke.width / 2));
                add(Kind::Drawing, std::move(disc), 1);
            } else {
                auto at = [&](double t) {
                    const double a = stroke.start + (stroke.end - stroke.start) * t;
                    return centre + Vec2{std::cos(a), std::sin(a)} * stroke.radius;
                };
                const auto n = arc_chord_count(stroke.radius, std::abs(stroke.end - stroke.start), .0005, 8);
                for (int i = 0; i < n; ++i)
                    add(Kind::Drawing, Shape::capsule(at(double(i) / n), at(double(i + 1) / n), stroke.width / 2), 1);
            }
            return;
        }
        for (std::size_t i = 1; i < stroke.points.size(); ++i)
            add(Kind::Drawing, Shape::capsule(point(stroke.points[i - 1]), point(stroke.points[i]),
                std::max(.025, stroke.width / 2)), 1);
    };
    for (const auto& stroke : sheet.strokes) draw(stroke);
    for (const auto& stroke : labels) draw(stroke);
}

void Selection::thermal(const ThermalOverlayCase& grid) {
    if (!grid.converged || !grid.solved_board.fill_current || grid.solved_board.sha256 != crop.board_sha256 ||
        grid.solved_board.layers != layers)
        throw std::invalid_argument("No current thermal solution");
    // Show the peak across visible layers. A cold layer must never cover
    // a hot one. Keep each layer that has the peak value.
    for (std::size_t y = 0; y < grid.ny; ++y) for (std::size_t x = 0; x < grid.nx; ++x) {
        std::uint64_t winners = 0;
        double peak = 0;
        for (std::size_t layer = 0; layer < layers.size(); ++layer) {
            if (!(crop.layer_mask & bit(layer))) continue;
            const auto t = grid.temperature_c.at((layer * grid.ny + y) * grid.nx + x);
            if (!std::isfinite(t)) continue;
            if (!winners || t > peak) {
                peak = t;
                winners = 0;
            }
            if (t == peak) winners |= bit(layer);
        }
        if (!winners) continue;
        const auto a = grid.x0_mm + x * grid.dx_mm, b = grid.y0_mm + y * grid.dy_mm;
        add(Kind::ThermalCell, Shape::rect(a, b, a + grid.dx_mm, b + grid.dy_mm), winners,
            {}, {}, {}, {}, {}, 0, peak);
    }
}

namespace {
std::uint32_t colour(const Entity& e) {
    if (e.temperature_c) {
        const auto index = std::clamp((*e.temperature_c - 25) * 2.55, 0., 255.);
        return ThermalIrOverlayEngine::inferno(static_cast<std::uint8_t>(index));
    }
    if (e.kind == Kind::Silkscreen || e.kind == Kind::Polarity) return 0xffffff;
    if (e.kind == Kind::SplitPlane || e.kind == Kind::Pour) return 0x488766;
    if (e.kind == Kind::Drawing || e.kind == Kind::Pin) return 0x86e4da;
    return e.layer_mask & 1 ? 0xff694b : 0x558cfc;
}

std::string identify(const Entity& e) {
    const auto b = e.shape_mm.bbox();
    return e.refdes + (e.pin.empty() ? "" : "." + e.pin) + " " + e.net_name + " (" +
           std::to_string((b.x0 + b.x1) / 2) + ", " + std::to_string((b.y0 + b.y1) / 2) + " mm)";
}
} // namespace

LassoInspectionRequest Selection::render(const std::atomic_bool& cancel) && {
    std::vector<std::uint8_t> pixels(4ULL * crop.width * crop.height, 255);
    for (std::size_t i = 0; i < pixels.size(); i += 4)
        pixels[i] = pixels[i + 1] = pixels[i + 2] = 24;
    const double half = .5 / crop.pixels_per_mm.x;
    for (bool background : {true, false}) for (const auto& e : manifest.entities) {
        if ((e.kind == Kind::Pour) != background) continue;
        const auto box = e.shape_mm.bbox();
        const auto a = crop.world_to_crop({box.x0, box.y0}), b = crop.world_to_crop({box.x1, box.y1});
        const auto rgb = colour(e);
        const int left = std::max(0, static_cast<int>(std::floor(std::min(a.x, b.x) - .5)));
        const int top = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y) - .5)));
        for (int y = top; y < static_cast<int>(crop.height) && y <= std::max(a.y, b.y) + .5; ++y) {
            if (cancel) return {};
            for (int x = left; x < static_cast<int>(crop.width) && x <= std::max(a.x, b.x) + .5; ++x) {
                if (dist_point_shape(crop.crop_to_world({x + .5, y + .5}), e.shape_mm) > half) continue;
                const auto i = 4 * (y * crop.width + x);
                pixels[i] = static_cast<std::uint8_t>(rgb >> 16);
                pixels[i + 1] = static_cast<std::uint8_t>(rgb >> 8);
                pixels[i + 2] = static_cast<std::uint8_t>(rgb);
            }
        }
    }
    crop.pixel_sha256 = input_sha256({reinterpret_cast<const char*>(pixels.data()), pixels.size()});
    return {{crop, std::move(pixels)}, std::move(manifest), std::move(layers)};
}

void VisualLasso::clear() {
    cancel_ = true;
    armed_ = false;
    view_.reset();
    anchor_.reset();
    result_ = {};
    detail_.clear();
    status.clear();
    page_ = 0;
}

void VisualLasso::arm() {
    clear();
    armed_ = true;
    status = "Drag to inspect. Esc cancels.";
}

void VisualLasso::poll() {
    if (!busy() || job_.wait_for(0s) != std::future_status::ready) return;
    try {
        auto done = job_.get();
        if (cancel_) return;
        result_ = std::move(done);
        status = result_.status;
    } catch (const std::exception& e) {
        if (!cancel_) status = e.what();
    }
}

void VisualLasso::start(const LassoCanvas& canvas, Vec2 a, Vec2 b, Capture capture) {
    const auto box = canvas.drag_mm(a, b);
    if (!box || busy()) return;
    auto crop = crop_bounds(canvas.frame, *box);
    clear();
    view_ = crop.view;
    revision_ = crop.board_sha256;
    mask_ = crop.layer_mask;
    cancel_ = false;
    status = "Inspecting locally. Esc cancels.";
    job_ = std::async(std::launch::async, [this, crop, capture = std::move(capture), worker = pack] {
        Result out;
        auto selection = capture(crop, cancel_);
        auto note = std::move(selection.note);
        auto request = std::move(selection).render(cancel_);
        if (cancel_) return out;
        out.inspection = inspect_lasso(request, cancel_, worker.open(cancel_));
        const auto& entities = request.manifest.entities;
        for (const auto& e : entities) if (e.temperature_c) out.heat.push_back(e);
        for (const auto& f : out.inspection.findings()) {
            auto line = f.explanation + "  " + identify(entities.at(f.object));
            if (f.peer != f.object) line += " / " + identify(entities.at(f.peer));
            out.descriptions.push_back(std::move(line));
        }
        const auto source = out.inspection.source();
        out.status = source == InspectionSource::Spatial ? "C++ checks (vision unavailable)" :
                     source == InspectionSource::Vision ? "Local vision + C++ checks" :
                     source == InspectionSource::Rejected ? "Invalid vision reply" : "Cancelled";
        out.status += " | " + std::to_string(entities.size()) + " objects | " +
                      std::to_string(out.descriptions.size()) + " findings";
        if (!note.empty()) out.status += "\n" + note;
        return out;
    });
}

bool VisualLasso::pcb(const GuiPcb& pcb, Vec2 origin, Vec2 size, Vec2 centre, double zoom,
                      View view, const GuiLayerFilter* filter, bool bottom) {
    if (!owns(view) || pcb.layers().empty()) return false;
    std::uint64_t mask = 0;
    for (std::size_t l = 0; l < pcb.board().copper_layer_names().size(); ++l)
        if (filter ? filter->is_copper_visible(static_cast<int>(l)) : pcb.visible(l)) mask |= bit(l);
    auto key = pcb.board_hash();
    if (filter) key = input_sha256(key + std::to_string(filter->show_pads) + std::to_string(filter->show_parts) +
                                  std::to_string(filter->show_vias) + std::to_string(filter->show_pours));
    const auto canvas = surface(view, key, origin, size, centre, zoom, ImGui::GetIO().DisplayFramebufferScale.x,
                                mask, bottom);
    return interact(canvas, [&] {
        return [snapshot = pcb.snapshot(), visible = filter ? std::optional(*filter) : std::nullopt]
               (const Crop& crop, const std::atomic_bool& cancel) {
            Selection data;
            data.crop = crop;
            GuiPcb copy;
            copy.load(snapshot, true);
            KiCadDesignRules limits;
            if (snapshot.design->project) limits = parse_kicad_project_rules(*snapshot.design->project);
            data.board(copy, limits, visible ? &*visible : nullptr, cancel);
            if (crop.view != View::ThermalIR || cancel) return data;
            try {
                auto model = ThermalDcBoard::from_kicad_pcb(copy.board());
                if (model.heat_sources.empty()) throw std::runtime_error("Thermal view needs part power data.");
                ThermalDcOptions options;
                options.cancelled = [&] { return cancel.load(); };
                options.auto_coarsen = true;
                options.max_cells_per_layer = 4096;
                const auto report = solve_coupled_thermal_dc(model, options);
                data.thermal(ThermalOverlayCase::from_report(report, "Board", crop.board_sha256, true));
            } catch (const std::exception& e) {
                data.note = std::string("Thermal check unavailable. ") + e.what();
            }
            return data;
        };
    });
}

bool VisualLasso::schematic(const GuiSchematicEditor& editor, const schematic::Sheet& sheet, Vec2 origin, Vec2 size) {
    if (!owns(View::Schematic)) return false;
    std::string revision = sheet.path;
    for (const auto& [path, text] : editor.document().files()) revision += input_sha256(path) + input_sha256(text);
    const auto canvas = surface(View::Schematic, input_sha256(revision), origin, size, point(sheet.camera.center),
                                sheet.camera.scale, ImGui::GetIO().DisplayFramebufferScale.x, 1);
    return interact(canvas, [&] {
        return [sheet, nets = editor.netlist()](const Crop& crop, const std::atomic_bool&) {
            Selection data;
            data.crop = crop;
            data.sheet(sheet, nets);
            return data;
        };
    });
}

bool VisualLasso::interact(const LassoCanvas& c, const std::function<Capture()>& snapshot) try {
    poll();
    if (view_ && (revision_ != c.frame.board_sha256 || mask_ != c.frame.layer_mask)) {
        clear();
        return false;
    }
    const auto& io = ImGui::GetIO();
    const Vec2 mouse{io.MousePos.x, io.MousePos.y};
    const auto hover = ImGui::IsItemHovered();
    const auto click = ImGui::IsItemClicked();
    auto* draw = ImGui::GetWindowDrawList();
    const auto accent = ImGui::GetColorU32(ImGuiCol_NavCursor);
    const bool selecting = armed_;
    if (armed_) {
        if (hover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (click && !busy()) {
            view_ = c.frame.view;
            revision_ = c.frame.board_sha256;
            mask_ = c.frame.layer_mask;
            anchor_ = mouse;
        }
        if (anchor_ && view_ == c.frame.view) {
            draw->AddRect(pixel(*anchor_), io.MousePos, accent, 0, 0, 2);
            if (ImGui::IsMouseReleased(0)) {
                const auto a = *anchor_;
                anchor_.reset();
                if (c.drag_mm(a, mouse)) start(c, a, mouse, snapshot());
            }
        }
    }
    for (const auto& cell : result_.heat) {
        const auto b = cell.shape_mm.bbox();
        const auto rgb = colour(cell);
        draw->AddRectFilled(pixel(c.world_to_screen({b.x0, b.y0})), pixel(c.world_to_screen({b.x1, b.y1})),
                            IM_COL32(rgb >> 16, (rgb >> 8) & 255, rgb & 255, 150));
    }
    auto polys = result_.inspection.project(c, {ImGui::GetFontSize() * 3, ImGui::GetTextLineHeightWithSpacing()});
    std::size_t pages = 1;
    for (const auto& p : polys) pages = std::max(pages, p.page + 1);
    page_ %= pages;
    if (hover && ImGui::IsKeyPressed(ImGuiKey_Tab)) {
        page_ = (page_ + 1) % pages;
        detail_.clear();
    }
    auto outline = [&](const auto& loop) {
        auto last = loop.back();
        for (auto v : loop) {
            draw->AddLine(pixel(last), pixel(v), accent, 3);
            last = v;
        }
    };
    bool hit = false;
    for (const auto& p : polys) {
        if (p.page != page_) continue;
        outline(p.screen);
        for (const auto& hole : p.holes_screen) outline(hole);
        if (p.label) {
            const auto& b = *p.label;
            draw->AddRectFilled(pixel({b.x0, b.y0}), pixel({b.x1, b.y1}), ImGui::GetColorU32(ImGuiCol_Button));
            draw->AddText(pixel({b.x0 + 3, b.y0}), ImGui::GetColorU32(ImGuiCol_Text),
                          ("#" + std::to_string(p.findings.front() + 1)).c_str());
        }
        if (hover && p.hit(mouse)) {
            hit = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            std::string lines;
            for (auto index : p.findings) lines += result_.descriptions.at(index) + "\n";
            if (click) detail_ = lines;
            ImGui::SetTooltip("%s", lines.c_str());
        }
    }
    auto title = status;
    if (pages > 1) title += " | Tab " + std::to_string(page_ + 1) + "/" + std::to_string(pages);
    if (!detail_.empty()) title += "\n" + detail_;
    const auto pos = pixel(c.screen_origin + Vec2{4, 4});
    const auto extent = ImGui::CalcTextSize(title.c_str());
    draw->AddRectFilled(pos, {pos.x + extent.x, pos.y + extent.y}, ImGui::GetColorU32(ImGuiCol_WindowBg));
    draw->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), title.c_str());
    return selecting || hit;
} catch (const std::exception& e) {
    anchor_.reset();
    status = e.what();
    return true;
}
} // namespace kr::gui_ai
