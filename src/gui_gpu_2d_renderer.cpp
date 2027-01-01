// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_gpu_2d_renderer.hpp"
#include "kr/gui_layer_grid.hpp"
#include "kr/gui_pcb.hpp"
#include "imgui.h"

#include <atomic>
#include <bit>
#include <cstring>
#include <numbers>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#else
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#endif

namespace kr::gpu2d {
namespace {
void* desktop = nullptr;
std::atomic<std::uint64_t> serial{0};

std::uint64_t bit(int layer) { return layer >= 0 && layer < 64 ? std::uint64_t{1} << layer : 0; }
unsigned low(std::uint64_t x) { return static_cast<unsigned>(x); }
unsigned high(std::uint64_t x) { return static_cast<unsigned>(x >> 32); }
unsigned net(int id) { return static_cast<unsigned>(std::max(0, id)); }

TrackCapsuleInstance track(float x, float y, float x2, float y2, float r, std::uint64_t mask, int id,
                           Kind kind = Track) {
    const float dx = x2 - x, dy = y2 - y, length = std::hypot(dx, dy);
    return {(x + x2) / 2, (y + y2) / 2, length / 2 + r, r,   length ? dx / length : 1, length ? dy / length : 0, r, 0,
            low(mask),    high(mask),   net(id),        kind};
}

PadInstance pad(const GuiQuickPad& p, std::uint64_t layers) {
    const float a = -p.rot_deg * (std::numbers::pi_v<float> / 180);
    const float side = std::min(p.sx, p.sy);
    float r = 0;
    if (p.shape == GuiPadShape::Circle || p.shape == GuiPadShape::Oval) r = side / 2;
    if (p.shape == GuiPadShape::RoundRect) r = side * std::clamp(p.roundrect_rratio, 0.f, .5f);
    const auto mask = p.thru_hole ? layers : bit(p.layer_idx);
    return {p.x,       p.y,        p.sx / 2,      p.sy / 2, std::cos(a), std::sin(a), r, p.drill_mm / 2,
            low(mask), high(mask), net(p.net_id), Pad};
}

ViaInstance via(const GuiQuickVia& v) {
    const float r = v.size_mm / 2;
    std::uint64_t mask = 0;
    for (int i = std::max(0, v.start_layer_idx); i <= std::min(63, v.end_layer_idx); ++i) mask |= bit(i);
    return {v.x, v.y, r, r, 1, 0, r, v.drill_mm / 2, low(mask), high(mask), net(v.net_id), Via};
}

Instance triangle(GuiVec2 a, GuiVec2 b, GuiVec2 c, std::uint64_t mask, int id) {
    if ((b.x - a.x) * (c.y - a.y) < (b.y - a.y) * (c.x - a.x)) std::swap(b, c);
    return {a.x, a.y, b.x, b.y, c.x, c.y, 0, 0, low(mask), high(mask), net(id), Zone};
}

Box bounds(const Instance& p) {
    if (p.kind == Zone || p.kind == PadTriangle)
        return {std::min({p.x, p.half_x, p.cosine}), std::min({p.y, p.half_y, p.sine}),
                std::max({p.x, p.half_x, p.cosine}), std::max({p.y, p.half_y, p.sine})};
    const float w = std::abs(p.cosine) * p.half_x + std::abs(p.sine) * p.half_y;
    const float h = std::abs(p.sine) * p.half_x + std::abs(p.cosine) * p.half_y;
    return {p.x - w, p.y - h, p.x + w, p.y + h};
}

int layer_of(const Instance& p, const Uniforms& u) {
    const auto mask = std::uint64_t(p.layers_lo & u.mask[0]) | (std::uint64_t(p.layers_hi & u.mask[1]) << 32);
    if (!mask || !(u.mask[2] & bit(p.kind))) return -1;
    if (u.view[2] < 64 && (mask & bit(static_cast<int>(u.view[2])))) return static_cast<int>(u.view[2]);
    if (u.mask[3] == static_cast<unsigned>(LayerMode::Hide) && p.kind != Outline) return -1;
    return std::countr_zero(mask);
}

bool inside(const Instance& p, float x, float y, float scale) {
    if (p.kind == Zone || p.kind == PadTriangle) {
        // Include the top and left edges only. Adjacent triangles share one sample.
        const auto edge = [&](ZoneTriVertex a, ZoneTriVertex b) {
            const float dx = b[0] - a[0], dy = b[1] - a[1];
            const float d = dx * (y - a[1]) - dy * (x - a[0]);
            return d > 0 || (d == 0 && (dy < 0 || (dy == 0 && dx > 0)));
        };
        const ZoneTriVertex a{p.x, p.y}, b{p.half_x, p.half_y}, c{p.cosine, p.sine};
        return edge(a, b) && edge(b, c) && edge(c, a);
    }
    const float dx = x - p.x, dy = y - p.y;
    if (p.kind == Marker) {
        const float r = std::hypot(dx, dy) * scale;
        return r >= 2 && r <= 4;
    }
    float r = p.kind == Outline || p.kind == ZoneOutline ? .75f / scale : p.radius;
    if (p.kind == Track) r = std::max(r, .6f / scale);
    const float qx = std::max(0.f, std::abs(dx * p.cosine + dy * p.sine) - (p.half_x - p.radius));
    const float qy = std::max(0.f, std::abs(dy * p.cosine - dx * p.sine) - (p.half_y - p.radius));
    return qx * qx + qy * qy <= r * r;
}
} // namespace

void Uniforms::show(unsigned layer, bool on) {
    if (layer >= 64) return;
    auto& word = mask[layer / 32];
    const auto flag = 1u << (layer % 32);
    if (on)
        word |= flag;
    else
        word &= ~flag;
}

void Batch::build(const GuiQuickBoardScene& s, unsigned workers) {
    const auto tracks = s.pours.size(), pads = tracks + s.tracks.size(), vias = pads + s.pads.size();
    items_.resize(vias + s.vias.size());
    const auto layers =
        s.copper_layers.size() >= 64 ? ~std::uint64_t{0} : bit(static_cast<int>(s.copper_layers.size())) - 1;
    const auto fill = [&](unsigned start) {
        for (std::size_t i = start; i < items_.size(); i += workers) {
            if (i < tracks) {
                const auto& t = s.pours[i];
                items_[i] = triangle(t.a, t.b, t.c, bit(t.layer), t.net_id);
            } else if (i < pads) {
                const auto& t = s.tracks[i - tracks];
                items_[i] = track(t.x1, t.y1, t.x2, t.y2, t.width_mm / 2, bit(t.layer_idx), t.net_id);
            } else if (i < vias)
                items_[i] = pad(s.pads[i - pads], layers);
            else
                items_[i] = via(s.vias[i - vias]);
        }
    };
    workers = std::clamp(workers, 1u, 32u);
    {
        std::vector<std::jthread> pool;
        for (unsigned i = 1; i < workers; ++i) pool.emplace_back(fill, i);
        fill(0);
    }
    // Keep the front copper above the back copper. The order in each layer is stable.
    const auto back_first = [](const Instance& a, const Instance& b) {
        return a.layers_hi != b.layers_hi ? a.layers_hi > b.layers_hi : a.layers_lo > b.layers_lo;
    };
    std::stable_sort(items_.begin(), items_.begin() + tracks, back_first);
    std::stable_sort(items_.begin() + tracks, items_.begin() + pads, back_first);
    index();
}

bool Batch::build(const GuiPcb& pcb) {
    if (pcb.layers().size() > 64) return false;
    items_.clear();
    const auto mm = [](double v) { return static_cast<float>(v * .001); };
    for (const auto& o : pcb.objects()) {
        std::uint64_t mask = 0;
        for (auto l : o.layers) mask |= bit(static_cast<int>(l));
        const auto& s = o.shape;
        const auto& board = pcb.board();
        const int id = pcb.net_id(o);
        const auto capsule = [&](const Shape& shape, Kind kind) {
            const Vec2 b = shape.kind == Shape::Kind::Circle ? shape.a : shape.b;
            items_.push_back(track(mm(shape.a.x), mm(shape.a.y), mm(b.x), mm(b.y), mm(shape.r), mask, id, kind));
        };
        if (o.kind == GuiPcbKind::Zone) {
            // Use actual saved fills. The zone outline can contain unfilled gaps and keepouts.
            const auto& zone = board.zones[o.index];
            if (!zone.is_keepout) for (const auto& fill : zone.filled_polygons) {
                const auto layer = std::ranges::find(pcb.layers(), fill.layer);
                if (layer == pcb.layers().end() || fill.pts_um.size() < 3) continue;
                const auto filled = bit(static_cast<int>(layer - pcb.layers().begin()));
                std::vector<GuiVec2> pts;
                for (auto v : fill.pts_um) pts.push_back({mm(v.x), mm(v.y)});
                const auto mesh = gui_triangulate_polygon(pts);
                for (auto t : mesh.tris)
                    items_.push_back(triangle(mesh.vertices[t.i0], mesh.vertices[t.i1], mesh.vertices[t.i2], filled, id));
            }
            const auto ring = [&](const Shape& poly) {
                for (std::size_t i = 0; i < poly.pts.size(); ++i)
                    capsule(Shape::capsule(poly.pts[i], poly.pts[(i + 1) % poly.pts.size()], 0), ZoneOutline);
            };
            ring(s);
            for (const auto& hole : s.holes) ring(hole);
        } else if (s.kind == Shape::Kind::Polygon) {
            std::vector<GuiVec2> pts;
            for (auto v : s.pts) pts.push_back({mm(v.x), mm(v.y)});
            auto mesh = gui_triangulate_polygon(pts);
            if (mesh.tris.empty()) return false;
            for (auto t : mesh.tris) {
                auto face = triangle(mesh.vertices[t.i0], mesh.vertices[t.i1], mesh.vertices[t.i2], mask, id);
                face.kind = PadTriangle;
                items_.push_back(face);
            }
        } else {
            capsule(s, o.kind == GuiPcbKind::Part ? Marker : o.kind == GuiPcbKind::Edge ? Outline : Track);
            if (o.kind == GuiPcbKind::Via) {
                items_.back().kind = Via;
                items_.back().drill = mm(board.vias[o.index].drill_um / 2);
            }
            if (o.kind == GuiPcbKind::Pad) items_.back().kind = Pad;
        }
        if (o.kind == GuiPcbKind::Pad) {
            if (auto hole = board.footprints[o.index].pads[o.pad].hole_shape_world()) capsule(*hole, Drill);
        }
    }
    index();
    return true;
}

void Batch::index() {
    nets_.clear();
    grid_ = {};
    for (std::size_t i = 0; i < items_.size(); ++i) {
        grid_.set(i, bounds(items_[i]));
        if (items_[i].net_id) nets_[items_[i].net_id].push_back(i);
    }
    revision_ = ++serial;
}

void Batch::replace(std::size_t id, Instance p) {
    auto& old = items_.at(id);
    if (old.net_id) std::erase(nets_.at(old.net_id), id);
    if (p.net_id) {
        auto& group = nets_[p.net_id];
        group.insert(std::lower_bound(group.begin(), group.end(), id), id);
    }
    old = p;
    grid_.set(id, bounds(p));
    revision_ = ++serial;
}

Drag Batch::start_drag(Vec2 mm, double radius, const Uniforms& u) const {
    Drag d;
    d.neighbors = grid_.query(mm, radius);
    bool active = false;
    for (auto i : d.neighbors) {
        const auto& p = items_[i];
        const int layer = layer_of(p, u);
        if (layer < 0 || !inside(p, static_cast<float>(mm.x), static_cast<float>(mm.y), u.camera[2])) continue;
        const bool on_top = static_cast<unsigned>(layer) == u.view[2];
        if (!active || on_top) {
            d.hit = i;
            active = on_top;
        }
    }
    if (d.hit) {
        const auto id = items_[*d.hit].net_id;
        if (id)
            d.connected = nets_.at(id);
        else
            d.connected.push_back(*d.hit);
    }
    return d;
}

Uniforms parameters(const GuiQuickBoardScene& s, const GuiLayerFilter& f, const GuiCamera2D& c, unsigned w,
                    unsigned h) {
    Uniforms u;
    u.view = {w, h, 64, 0};
    u.camera = {c.center_x_mm, c.center_y_mm, c.px_per_mm, 1};
    for (unsigned i = 0; i < std::min(s.copper_layers.size(), u.palette.size()); ++i) {
        const auto col = gui_copper_layer_color(s.copper_layers[i], static_cast<int>(i));
        u.palette[i] = {col.r / 255.f, col.g / 255.f, col.b / 255.f, col.a / 255.f};
        u.show(i, f.is_copper_visible(static_cast<int>(i)));
    }
    if (!f.show_pads) u.mask[2] &= ~(1u << Pad);
    if (!f.show_vias) u.mask[2] &= ~(1u << Via);
    if (!f.show_pours) u.mask[2] &= ~(1u << Zone);
    return u;
}

Image reference(const Batch& batch, const Uniforms& u) {
    const auto [w, h, active, selected] = u.view;
    const auto [cx, cy, scale, opacity] = u.camera;
    if (!w || !h || w > 16384 || h > 16384 || !(scale > 0)) return {};
    Image result(std::size_t(w) * h);
    const auto clip = [](double v, unsigned n) { return static_cast<unsigned>(std::clamp(v, 0., double(n))); };
    const auto mode = static_cast<LayerMode>(u.mask[3]);
    for (unsigned pass = 0; pass < u.passes(); ++pass) {
        for (const auto& p : batch.data()) {
            const int l = layer_of(p, u);
            const bool front = static_cast<unsigned>(l) == active;
            const bool lit = selected && selected == p.net_id;
            const unsigned order = lit && mode == LayerMode::Dim ? 2u : front ? 1u : 0u;
            if (l < 0 || order != pass) continue;
            auto color = copper_color(u.palette[static_cast<unsigned>(l)], front, mode, selected != 0, lit, u.highlight);
            if (p.kind == Zone) color[3] *= .375f;
            const auto b = bounds(p).inflated(5 / scale);
            const auto endx = clip((b.x1 - cx) * scale + w * .5, w), endy = clip((b.y1 - cy) * scale + h * .5, h);
            for (auto j = clip((b.y0 - cy) * scale + h * .5, h); j < endy; ++j) {
                for (auto i = clip((b.x0 - cx) * scale + w * .5, w); i < endx; ++i) {
                    const float x = cx + (float(i) + .5f - float(w) * .5f) / scale;
                    const float y = cy + (float(j) + .5f - float(h) * .5f) / scale;
                    if (!inside(p, x, y, scale)) continue;
                    const float dx = x - p.x, dy = y - p.y;
                    const bool hole = p.kind == Drill || dx * dx + dy * dy < p.drill * p.drill;
                    auto src = hole ? u.hole : color;
                    const float alpha = std::clamp(src[3] * (hole || p.kind == Outline ? 1.f : opacity), 0.f, 1.f);
                    src[3] = 1;
                    auto& pixel = result[std::size_t(j) * w + i];
                    unsigned next = 0;
                    for (unsigned k = 0; k < 4; ++k) {
                        const float dst = float((pixel >> (k * 8)) & 255);
                        next |= static_cast<unsigned>(
                                    std::clamp(src[k] * 255 * alpha + dst * (1 - alpha), 0.f, 255.f) + .5f)
                                << (k * 8);
                    }
                    pixel = next;
                }
            }
        }
    }
    return result;
}

// Insert this code between the input and output declarations of each shader.
// Six vertices per pass. In Dim mode draw the selected net above both copper passes.
const char* vertex_body() {
    return R"(
    uint lo = ids.x & flags.x, hi = ids.y & flags.y;
    uint layer = 0u;
    uint bits = lo;
    if (lo == 0u) { layer = 32u; bits = hi; }
    if (bits != 0u) {
        while ((bits & 1u) == 0u) { layer++; bits >>= 1u; }
    }
    uint activeBits = screen.z < 32u ? lo : hi;
    bool front = screen.z < 64u && (activeBits & (1u << (screen.z & 31u))) != 0u;
    if (front) layer = screen.z;
    bool lit = screen.w != 0u && screen.w == ids.z;
    uint order = lit && flags.w == 1u ? 2u : (front ? 1u : 0u);
    bool visible = bits != 0u && (flags.z & (1u << ids.w)) != 0u && order == vid / 6u;
    if (flags.w == 2u && !front && ids.w != 6u) visible = false;
    F4 tint = palette[layer];
    if (front) tint = F4(min(tint.rgb*1.15,F3(1.0,1.0,1.0)),tint.a);
    if (!front && flags.w == 1u) {
        float grey = (tint.x+tint.y+tint.z)*0.15;
        tint = F4(grey,grey,grey,tint.a);
    }
    if (screen.w != 0u) {
        if (screen.w == ids.z) tint = highlight;
        else if (!front || flags.w == 0u) tint.a *= 0.25;
    }
    uint v = vid % 6u;
    F2 corner = F2(v==1u || v==4u || v==5u ? 1.0 : -1.0, v==0u || v==1u || v==4u ? -1.0 : 1.0);
    F2 base = (rect.xy-camera.xy)*camera.z;
    F2 extent = (rect.zw-axis.zz)*camera.z;
    float radius = axis.z*camera.z;
    if (ids.w == 1u) radius = max(radius,0.6);
    if (ids.w == 6u || ids.w == 8u) radius = 0.75;
    if (ids.w == 5u) radius = 4.0;
    F2 localPos = corner*(extent + F2(radius+0.5,radius+0.5));
    F2 pos = base+F2(dot(localPos,F2(axis.x,-axis.y)),dot(localPos,axis.yx));
    if (ids.w == 0u || ids.w == 7u) {
        pos = ((v==0u ? rect.xy : v==1u ? rect.zw : axis.xy)-camera.xy)*camera.z;
        if (ids.w == 0u) tint.a *= 0.375;
        localPos = F2(0.0,0.0);
    }
    if (ids.w == 4u) tint = hole;
    if (ids.w != 4u && ids.w != 6u) tint.a *= camera.w;
    OUT_COLOR = tint;
    OUT_LOCAL = localPos;
    OUT_SHAPE = F4(extent,radius,axis.w*camera.z);
    OUT_KIND = ids.w;
    OUT_HOLE = hole;
    OUT_POS = visible ? F4(pos*F2(2.0,Y_SCALE)/F2(float(screen.x),float(screen.y)),0.0,1.0) : F4(2.0,2.0,0.0,1.0);
)";
}

const char* fragment_body() {
    return R"(
    F2 q = max(abs(IN_LOCAL)-IN_SHAPE.xy,F2(0.0,0.0));
    float d = dot(IN_LOCAL,IN_LOCAL);
    if (IN_KIND != 0u && IN_KIND != 7u && (dot(q,q)>IN_SHAPE.z*IN_SHAPE.z || (IN_KIND==5u && d<4.0))) KILL;
    F4 value = d < IN_SHAPE.w*IN_SHAPE.w ? IN_HOLE : IN_COLOR;
    RETURN_COLOR(value);
)";
}

void desktop_context(void* handle) { desktop = handle; }

#ifndef _WIN32
namespace {
struct Binding {
    GLint previous = 0;
    Binding() { glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous); }
    ~Binding() { glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous)); }
};

struct Texture {
    GLuint name = 0;
    GLsizei width = 0, height = 0;
    ~Texture() {
        if (desktop && name) glDeleteTextures(1, &name);
    }
    bool set(const Uniforms& u, const void* bytes) {
        Binding binding;
        if (!name) glGenTextures(1, &name);
        glBindTexture(GL_TEXTURE_2D, name);
        const auto w = static_cast<GLsizei>(u.view[0]), h = static_cast<GLsizei>(u.view[1]);
        if (w != width || h != height) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
            width = w;
            height = h;
        } else if (bytes)
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
        if (glGetError() == GL_NO_ERROR) return true;
        width = 0;
        return false;
    }
};

class OpenGL final : public Device {
    GLuint program_ = 0, vao_ = 0, instances_ = 0, params_ = 0, fbo_ = 0;
    Texture target_;
    GLsizei count_ = 0;
    unsigned passes_ = 1;

    bool compile(GLenum type, const std::string& source) {
        const auto shader = glCreateShader(type);
        const char* text = source.c_str();
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok) glAttachShader(program_, shader);
        glDeleteShader(shader);
        return ok != 0;
    }

public:
    ~OpenGL() override {
        if (!desktop) return;
        glDeleteProgram(program_);
        glDeleteVertexArrays(1, &vao_);
        glDeleteBuffers(1, &instances_);
        glDeleteBuffers(1, &params_);
        glDeleteFramebuffers(1, &fbo_);
    }
    bool init() {
        const std::string common = R"(#version 330 core
#define F2 vec2
#define F3 vec3
#define F4 vec4
)";
        const std::string varyings = R"(
flat IO vec4 tintOut, shapeOut, holeOut;
flat IO uint typeOut;
IO vec2 uv;
)";
        const auto vs = common + "#define IO out\n" + varyings + R"(
layout(location=0) in vec4 rect;
layout(location=1) in vec4 axis;
layout(location=2) in uvec4 ids;
layout(std140) uniform Settings { vec4 palette[64]; vec4 camera; uvec4 screen, flags; vec4 hole, highlight; };
#define OUT_POS gl_Position
#define OUT_COLOR tintOut
#define OUT_LOCAL uv
#define OUT_SHAPE shapeOut
#define OUT_KIND typeOut
#define OUT_HOLE holeOut
#define Y_SCALE 2.0
void main() {
    uint vid = uint(gl_VertexID);
)" + vertex_body() + "}";
        const auto fs = common + "#define IO in\n" + varyings + R"(
out vec4 result;
#define IN_LOCAL uv
#define IN_SHAPE shapeOut
#define IN_KIND typeOut
#define IN_HOLE holeOut
#define IN_COLOR tintOut
#define KILL discard
#define RETURN_COLOR(x) result = x
void main() {
)" + fragment_body() + "}";
        program_ = glCreateProgram();
        if (!compile(GL_VERTEX_SHADER, vs) || !compile(GL_FRAGMENT_SHADER, fs)) return false;
        glLinkProgram(program_);
        GLint ok = 0;
        glGetProgramiv(program_, GL_LINK_STATUS, &ok);
        if (!ok) return false;
        glGenVertexArrays(1, &vao_);
        glGenBuffers(1, &instances_);
        glGenBuffers(1, &params_);
        glGenFramebuffers(1, &fbo_);
        return glGetError() == GL_NO_ERROR;
    }
    bool upload(std::span<const Instance> items) override {
        GLint vao = 0, buffer = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer);
        glBindVertexArray(vao_);
        glBindBuffer(GL_ARRAY_BUFFER, instances_);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(items.size_bytes()), items.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Instance), nullptr);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(Instance), reinterpret_cast<void*>(16));
        glVertexAttribIPointer(2, 4, GL_UNSIGNED_INT, sizeof(Instance), reinterpret_cast<void*>(32));
        for (GLuint i = 0; i < 3; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(static_cast<GLuint>(vao));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(buffer));
        count_ = static_cast<GLsizei>(items.size());
        return glGetError() == GL_NO_ERROR;
    }
    bool update(const Uniforms& u) override {
        GLint previous = 0;
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &previous);
        glBindBuffer(GL_UNIFORM_BUFFER, params_);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(u), &u, GL_STREAM_DRAW);
        glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(previous));
        passes_ = u.passes();
        return target_.set(u, nullptr);
    }
    bool draw(Image* pixels) override {
        GLint vao, program, draw, read, block, buffer, viewport[4], sr, dr, sa, da, er, ea;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &buffer);
        glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 0, &block);
        glGetIntegerv(GL_BLEND_SRC_RGB, &sr);
        glGetIntegerv(GL_BLEND_DST_RGB, &dr);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &sa);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &da);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &er);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &ea);
        constexpr GLenum caps[]{GL_SCISSOR_TEST, GL_CULL_FACE, GL_DEPTH_TEST, GL_BLEND, GL_DITHER};
        GLboolean enabled[5]{};
        for (int i = 0; i < 5; ++i) {
            enabled[i] = glIsEnabled(caps[i]);
            glDisable(caps[i]);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_.name, 0);
        glViewport(0, 0, target_.width, target_.height);
        const GLfloat clear[4]{};
        glClearBufferfv(GL_COLOR, 0, clear);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(program_);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, params_);
        glBindVertexArray(vao_);
        for (unsigned pass = 0; pass < passes_; ++pass)
            glDrawArraysInstanced(GL_TRIANGLES, static_cast<GLint>(pass * 6), 6, count_);
        if (pixels) {
            pixels->resize(std::size_t(target_.width) * target_.height);
            glReadPixels(0, 0, target_.width, target_.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels->data());
        }
        glBindVertexArray(vao);
        glUseProgram(program);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, block);
        glBindBuffer(GL_UNIFORM_BUFFER, buffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glBlendFuncSeparate(sr, dr, sa, da);
        glBlendEquationSeparate(er, ea);
        for (int i = 0; i < 5; ++i) {
            if (enabled[i])
                glEnable(caps[i]);
            else
                glDisable(caps[i]);
        }
        return glGetError() == GL_NO_ERROR;
    }
    std::uintptr_t texture() const override { return target_.name; }
};
} // namespace

std::unique_ptr<Device> gl_device() {
    if (!desktop) return {};
    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major * 10 + minor < 33) return {};
    auto gpu = std::make_unique<OpenGL>();
    if (!gpu->init()) return {};
    return gpu;
}
struct Renderer::Surface {
    Texture target;
    std::uintptr_t copy(const Uniforms& u, const Image& image) {
        return target.set(u, image.data()) ? target.name : 0;
    }
};
#else
namespace {
using Microsoft::WRL::ComPtr;
ID3D11Device* dx() { return static_cast<ID3D11Device*>(desktop); }

struct Texture {
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    D3D11_TEXTURE2D_DESC desc{};

    bool resize(const Uniforms& u) {
        if (target && desc.Width == u.view[0] && desc.Height == u.view[1]) return true;
        target.Reset();
        image.Reset();
        view.Reset();
        desc.Width = u.view[0];
        desc.Height = u.view[1];
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(dx()->CreateTexture2D(&desc, nullptr, &image)) &&
               SUCCEEDED(dx()->CreateShaderResourceView(image.Get(), nullptr, &view)) &&
               SUCCEEDED(dx()->CreateRenderTargetView(image.Get(), nullptr, &target));
    }
};

class Direct3D final : public Device {
    ComPtr<ID3D11DeviceContext> ctx_, commands_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11Buffer> instances_, params_;
    ComPtr<ID3D11BlendState> blend_;
    ComPtr<ID3D11RasterizerState> raster_;
    Texture target_;
    UINT count_ = 0;
    unsigned passes_ = 1;

public:
    bool init() {
        dx()->GetImmediateContext(&ctx_);
        if (FAILED(dx()->CreateDeferredContext(0, &commands_))) return false;
        const auto code = std::string(R"(
#define F2 float2
#define F3 float3
#define F4 float4
cbuffer Settings : register(b0) { float4 palette[64]; float4 camera; uint4 screen, flags; float4 hole, highlight; };
struct Output {
    float4 pos : SV_Position;
    nointerpolation float4 tint : COLOR0;
    float2 uv : TEXCOORD0;
    nointerpolation float4 shape : TEXCOORD1;
    nointerpolation uint kind : TEXCOORD2;
    nointerpolation float4 drill : TEXCOORD3;
};
#define OUT_POS o.pos
#define OUT_COLOR o.tint
#define OUT_LOCAL o.uv
#define OUT_SHAPE o.shape
#define OUT_KIND o.kind
#define OUT_HOLE o.drill
#define Y_SCALE -2.0
Output board_vertex(float4 rect : INSTANCE0, float4 axis : INSTANCE1, uint4 ids : INSTANCE2, uint vid : SV_VertexID) {
    Output o;
)") + vertex_body() + R"(
    return o;
}
#define IN_LOCAL i.uv
#define IN_SHAPE i.shape
#define IN_KIND i.kind
#define IN_HOLE i.drill
#define IN_COLOR i.tint
#define KILL discard
#define RETURN_COLOR(x) return x
float4 board_pixel(Output i) : SV_Target {
)" + fragment_body() + "}";
        ComPtr<ID3DBlob> vs, ps;
        if (FAILED(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, "board_vertex", "vs_5_0", 0, 0,
                              &vs, nullptr)) ||
            FAILED(D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, "board_pixel", "ps_5_0", 0, 0, &ps,
                              nullptr)) ||
            FAILED(dx()->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_)) ||
            FAILED(dx()->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_)))
            return false;
        const D3D11_INPUT_ELEMENT_DESC attrs[] = {
            {"INSTANCE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INSTANCE", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INSTANCE", 2, DXGI_FORMAT_R32G32B32A32_UINT, 0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
        if (FAILED(dx()->CreateInputLayout(attrs, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &layout_)))
            return false;
        D3D11_BUFFER_DESC uniform{};
        uniform.ByteWidth = sizeof(Uniforms);
        uniform.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        D3D11_BLEND_DESC blend{};
        blend.RenderTarget[0] = {TRUE,
                                 D3D11_BLEND_SRC_ALPHA,
                                 D3D11_BLEND_INV_SRC_ALPHA,
                                 D3D11_BLEND_OP_ADD,
                                 D3D11_BLEND_ONE,
                                 D3D11_BLEND_INV_SRC_ALPHA,
                                 D3D11_BLEND_OP_ADD,
                                 D3D11_COLOR_WRITE_ENABLE_ALL};
        return SUCCEEDED(dx()->CreateBuffer(&uniform, nullptr, &params_)) &&
               SUCCEEDED(dx()->CreateRasterizerState(&raster, &raster_)) &&
               SUCCEEDED(dx()->CreateBlendState(&blend, &blend_));
    }
    bool upload(std::span<const Instance> items) override {
        if (items.size_bytes() > UINT_MAX) return false;
        count_ = static_cast<UINT>(items.size());
        if (!count_) return true;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(items.size_bytes());
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA bytes{items.data(), 0, 0};
        return SUCCEEDED(dx()->CreateBuffer(&desc, &bytes, instances_.ReleaseAndGetAddressOf()));
    }
    bool update(const Uniforms& u) override {
        passes_ = u.passes();
        ctx_->UpdateSubresource(params_.Get(), 0, nullptr, &u, 0, 0);
        return target_.resize(u);
    }
    bool draw(Image* pixels) override {
        const auto w = target_.desc.Width, h = target_.desc.Height;
        const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        const float clear[4]{};
        commands_->OMSetRenderTargets(1, target_.target.GetAddressOf(), nullptr);
        commands_->ClearRenderTargetView(target_.target.Get(), clear);
        commands_->RSSetViewports(1, &viewport);
        commands_->RSSetState(raster_.Get());
        commands_->OMSetBlendState(blend_.Get(), nullptr, UINT_MAX);
        commands_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands_->IASetInputLayout(layout_.Get());
        const UINT stride = sizeof(Instance), offset = 0;
        commands_->IASetVertexBuffers(0, 1, instances_.GetAddressOf(), &stride, &offset);
        commands_->VSSetShader(vs_.Get(), nullptr, 0);
        commands_->VSSetConstantBuffers(0, 1, params_.GetAddressOf());
        commands_->PSSetShader(ps_.Get(), nullptr, 0);
        for (unsigned pass = 0; pass < passes_; ++pass)
            commands_->DrawInstanced(6, count_, pass * 6, 0);
        ComPtr<ID3D11CommandList> list;
        if (FAILED(commands_->FinishCommandList(FALSE, &list))) return false;
        ctx_->ExecuteCommandList(list.Get(), TRUE);
        if (pixels) {
            auto desc = target_.desc;
            desc.BindFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> copy;
            if (FAILED(dx()->CreateTexture2D(&desc, nullptr, &copy))) return false;
            pixels->resize(std::size_t(w) * h);
            ctx_->CopyResource(copy.Get(), target_.image.Get());
            D3D11_MAPPED_SUBRESOURCE data{};
            if (FAILED(ctx_->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &data))) return false;
            for (UINT y = 0; y < h; ++y)
                std::memcpy(pixels->data() + y * w,
                            static_cast<const char*>(data.pData) + std::size_t(y) * data.RowPitch, w * 4);
            ctx_->Unmap(copy.Get(), 0);
        }
        return SUCCEEDED(dx()->GetDeviceRemovedReason());
    }
    std::uintptr_t texture() const override { return reinterpret_cast<std::uintptr_t>(target_.view.Get()); }
};
} // namespace

struct Renderer::Surface {
    Texture target;
    std::uintptr_t copy(const Uniforms& u, const Image& image) {
        if (!target.resize(u)) return 0;
        ComPtr<ID3D11DeviceContext> context;
        dx()->GetImmediateContext(&context);
        context->UpdateSubresource(target.image.Get(), 0, nullptr, image.data(), u.view[0] * 4, 0);
        return reinterpret_cast<std::uintptr_t>(target.view.Get());
    }
};
#endif

Renderer::Renderer(bool software) : surface_(std::make_unique<Surface>()) {
    if (software) return;
#ifdef __APPLE__
    device_ = metal_device();
#elif defined(_WIN32)
    if (desktop && dx()->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0) {
        auto gpu = std::make_unique<Direct3D>();
        if (gpu->init()) device_ = std::move(gpu);
    }
#else
    device_ = gl_device();
#endif
}
Renderer::~Renderer() = default;

bool Renderer::update(const Uniforms& u) {
    uniforms_ = {};
    if (!u.view[0] || !u.view[1] || u.view[0] > 16384 || u.view[1] > 16384 || !(u.camera[2] > 0) ||
        !std::ranges::all_of(u.camera, [](float x) { return std::isfinite(x); }))
        return false;
    uniforms_ = u;
    if (device_ && !device_->update(u)) device_.reset();
    return true;
}

bool Renderer::render(const Batch& batch, Image* pixels) {
    if (!uniforms_.view[0]) return false;
    if (device_ && uploaded_ != batch.revision()) {
        if (device_->upload(batch.data())) {
            uploaded_ = batch.revision();
            ++builds_;
        } else
            device_.reset();
    }
    if (device_ && device_->draw(pixels)) return true;
    device_.reset();
    if (!pixels) return false;
    *pixels = reference(batch, uniforms_);
    return !pixels->empty();
}

std::uintptr_t Renderer::present(const Uniforms& u) {
    if (!update(u)) return 0;
    bool copy = !device_;
#ifdef __APPLE__
    copy = true;
#endif
    if (!render(batch_, copy ? &pixels_ : nullptr)) {
        if (copy || !render(batch_, &pixels_)) return 0;
        copy = true;
    }
    return copy ? surface_->copy(u, pixels_) : device_->texture();
}

std::uintptr_t Renderer::quick(const GuiQuickBoardScene& scene, const GuiLayerFilter& filter, const GuiCamera2D& cam,
                               unsigned w, unsigned h, std::optional<Vec2> press, const CanvasVisualModes& modes,
                               unsigned active) {
    if (scene.copper_layers.size() > 64) return 0;
    if (source_ != scene.geometry_key) {
        batch_.build(scene);
        source_ = scene.geometry_key;
        selected_ = 0;
    }
    auto u = parameters(scene, filter, cam, w, h);
    u.apply(modes);
    if (modes.transparent) for (auto& c : u.palette) c[3] = 1;
    u.view[2] = active;
    if (press) {
        const auto drag = batch_.start_drag(*press, 2, u);
        selected_ = drag.hit ? batch_.data()[*drag.hit].net_id : 0;
    }
    u.view[3] = selected_;
    return desktop ? present(u) : 0;
}

std::uintptr_t Renderer::editor(const GuiPcb& pcb, Color active, Color muted, Color background, int net_id,
                                const CanvasVisualModes& modes) {
    const auto& c = pcb.camera();
    if (!desktop || pcb.layers().empty() ||
        !(c.size.x >= 1 && c.size.x <= 16384 && c.size.y >= 1 && c.size.y <= 16384))
        return 0;
    if (source_ != pcb.geometry_key()) {
        if (!batch_.build(pcb)) return 0;
        source_ = pcb.geometry_key();
    }
    Uniforms u;
    u.view = {static_cast<unsigned>(c.size.x), static_cast<unsigned>(c.size.y), static_cast<unsigned>(pcb.active()),
              net(net_id)};
    u.camera = {static_cast<float>(c.center.x * .001), static_cast<float>(c.center.y * .001),
                static_cast<float>(c.scale * 1000), 1};
    u.apply(modes);
    u.hole = background;
    u.palette.fill(muted);
    u.palette[pcb.active()] = active;
    for (unsigned i = 0; i < pcb.layers().size(); ++i) {
        u.show(i, pcb.visible(i));
        if (modes.transparent && pcb.layers()[i].ends_with(".Cu")) {
            const auto c = gui_copper_layer_color(pcb.layers()[i], static_cast<int>(i));
            u.palette[i] = {c.r / 255.f, c.g / 255.f, c.b / 255.f, 1};
        }
    }
    return present(u);
}

// The board texture already contains alpha in its color channels.
void paint(ImDrawList* list, std::uintptr_t texture, float x, float y, float w, float h) {
    list->AddCallback(
        [](const ImDrawList*, const ImDrawCmd*) {
#ifdef _WIN32
            ComPtr<ID3D11DeviceContext> context;
            dx()->GetImmediateContext(&context);
            ComPtr<ID3D11BlendState> state;
            context->OMGetBlendState(&state, nullptr, nullptr);
            if (!state) return;
            D3D11_BLEND_DESC desc{};
            state->GetDesc(&desc);
            desc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            if (SUCCEEDED(dx()->CreateBlendState(&desc, state.ReleaseAndGetAddressOf())))
                context->OMSetBlendState(state.Get(), nullptr, UINT_MAX);
#else
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
#endif
        },
        nullptr);
    list->AddImage(texture, {x, y}, {x + w, y + h});
    list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}
} // namespace kr::gpu2d
