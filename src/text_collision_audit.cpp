// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/text_collision_audit.hpp"

#include "kr/geometry.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr {
namespace {
using Node = KiCadSExpr;
constexpr double tau = 2 * std::numbers::pi;

std::string field(const Node& n, std::string_view key) {
    const auto* p = n.find(key);
    return p ? p->atom_at(1) : "";
}

bool flag(const Node& n, std::string_view key) {
    if (const auto* p = n.find(key)) return p->size() == 1 || p->atom_at(1) == "yes";
    return std::any_of(n.items.begin(), n.items.end(), [&](const Node& a) {
        return !a.is_list && !a.quoted && a.atom == key;
    });
}

double number(const Node& n, std::size_t i) {
    const auto x = n.number_at(i);
    if (!std::isfinite(x) || std::abs(x) > 1e6) throw std::invalid_argument("Invalid drawing dimension");
    return x;
}
}  // namespace

std::string drawing_object_id(const Node& n, const std::string& owner) {
    auto uuid = field(n, "uuid");
    if (uuid.empty()) uuid = std::string("@") + std::to_string(n.byte_start);
    const auto kind = n.head() == "property" ? n.atom_at(1) : n.head();
    return (owner.empty() ? "" : owner + "/") + kind + "/" + uuid;
}

DrawingTextStyle drawing_text_style(const Node& n, const std::string& owner, bool schematic) {
    DrawingTextStyle s;
    s.id = drawing_object_id(n, owner);
    const auto* effects = n.find("effects");
    const auto* font = effects ? effects->find("font") : nullptr;
    if (!font) return s;
    s.face = field(*font, "face");
    if (flag(*font, "italic")) s.face += " italic";
    if (const auto* size = font->find("size")) {
        s.height = number(*size, 1);
        s.width = number(*size, 2);
    }
    if (const auto* pen = font->find("thickness")) s.thickness = number(*pen, 1);
    if (s.thickness == 0) s.thickness = schematic ? 0.1524 : 0.15;
    if (flag(*font, "bold")) s.thickness = std::min(s.width, s.height) / 5;
    if (const auto* j = effects->find("justify")) s.mirror = flag(*j, "mirror");
    return s;
}

namespace {
// KiCad Newstroke by Vladimir Uryvaev (CC0, KiCad tools/newstroke/README.txt).
// Printable ASCII measured
// with KiCad 10 pcbnew.PCB_TEXT.GetEffectiveTextShape at 2.1 mm, 0.21 mm pen.
// One unit = 1/21 em. Each pair is (x + 'B', y + 'V') from the left baseline.
// A space lifts the pen. The first number is the advance, including side bearings.
struct Glyph {
    int advance;
    std::string_view paths;
};
constexpr Glyph glyphs[] = {
    {16, ""},  // space
    {10, "GTHUGVFUGTGV GNFBGAHBGNGA"},  // !
    {16, "FAFE NANE"},  // "
    {21, "FHUH L?FZ SQDQ MZS?"},  // #
    {20, "FUIVNVPUQTRRRPQNPMNLJKHJGIFGFEGCHBJAOARB L>LY"},  // $
    {24, "FVVA IAKBLDKFIGGFFDGBIA UUVSUQSPQQPSQUSVUU"},  // %
    {26, "XVWVUURRMLKIJFJDKBMANAPBQDQEPGOHILHMGOGRHTIUKVNVPUQTTPUMUK"},  // &
    {10, "HAFE"},  // '
    {14, "M^L]JZIXHUGPGLHGIDJBL?M>"},  // (
    {14, "E^F]HZIXJUKPKLJGIDHBF?E>"},  // )
    {16, "JAJF EDJFOD GJJFMJ"},  // *
    {26, "GNWN OVOF"},  // +
    {10, "HUHVGXFY"},  // ,
    {26, "GNWN"},  // -
    {10, "GTHUGVFUGTGV"},  // .
    {22, "V@D["},  // /
    {20, "KAMAOBPCQERIRNQRPTOUMVKVIUHTGRFNFIGEHCIBKA"},  // 0
    {20, "RVFV LVLAJDHFFG"},  // 1
    {20, "FCGBIANAPBQCRERGQJEVRV"},  // 2
    {20, "EARAKINIPJQKRMRRQTPUNVHVFUET"},  // 3
    {20, "PHPV K@FOSO"},  // 4
    {20, "QAGAFKGJIINIPJQKRMRRQTPUNVIVGUFT"},  // 5
    {20, "PALAJBICGFFJFRGTHUJVNVPUQTRRRMQKPJNIJIHJGKFM"},  // 6
    {20, "EASAJV"},  // 7
    {20, "JJHIGHFFFEGCHBJANAPBQCRERFQHPINJJJHKGLFNFRGTHUJVNVPUQTRRRNQLPKNJ"},  // 8
    {20, "HVLVNUOTQQRMREQCPBNAJAHBGCFEFJGLHMJNNNPMQLRJ"},  // 9
    {10, "GTHUGVFUGTGV GIHJGKFJGIGK"},  // :
    {10, "HUHVGXFY GIHJGKFJGIGK"},  // ;
    {26, "WHGNWT"},  // <
    {26, "GKWK WQGQ"},  // =
    {26, "GHWNGT"},  // >
    {18, "JTKUJVIUJTJV FBHAMAOBPDPFOHNILJKKJMJN"},  // ?
    {27, "TLSKQJOJMKLLKNKPLRMSOTQTSSTR TJTRUSVSXRYPYKWHTFPELFIHGKFOGSIVLXPYTXWV"},  // @
    {18, "FPPP DVKARV"},  // A
    {21, "NKQLRMSOSRRTQUOVGVGANAPBQCRERGQIPJNKGK"},  // B
    {21, "STRUOVMVJUHSGQFMFJGFHDJBMAOARBSC"},  // C
    {21, "GVGALAOBQDRFSJSMRQQSOULVGV"},  // D
    {19, "GKNK QVGVGAQA"},  // E
    {18, "NKGK GVGAQA"},  // F
    {21, "RBPAMAJBHDGFFJFMGQHSJUMVOVRUSTSMOM"},  // G
    {22, "GVGA GKSK SVSA"},  // H
    {10, "GVGA"},  // I
    {16, "MAMPLSJUGVEV"},  // J
    {21, "GVGA SVJJ SAGM"},  // K
    {17, "QVGVGA"},  // L
    {24, "GVGANPUAUV"},  // M
    {22, "GVGASVSA"},  // N
    {22, "KAOAQBSDTHTOSSQUOVKVIUGSFOFHGDIBKA"},  // O
    {21, "GVGAOAQBRCSESHRJQKOLGL"},  // P
    {22, "UXSWQUNRLQJQ KVIUGSFOFHGDIBKAOAQBSDTHTOSSQUOVKV"},  // Q
    {21, "SVLL GVGAOAQBRCSESHRJQKOLGL"},  // R
    {20, "FUIVNVPUQTRRRPQNPMNLJKHJGIFGFEGCHBJAOARB"},  // S
    {16, "DAPA JVJA"},  // T
    {22, "GAGRHTIUKVOVQURTSRSA"},  // U
    {18, "DAKVRA"},  // V
    {24, "EAJVNGRVWA"},  // W
    {20, "EASV SAEV"},  // X
    {18, "KLKV DAKLRA"},  // Y
    {20, "EASAEVSV"},  // Z
    {14, "M]H]H?M?"},  // [
    {14, "@?RZ"},  // backslash
    {14, "E]J]J?E?"},  // ]
    {12, "DCH@LC"},  // ^
    {16, "BXRX"},  // _
    { 8, "D@GC"},  // `
    {19, "PVPKOIMHIHGI PUNVIVGUFSFQGOINNNPM"},  // a
    {19, "GVGA GIIHMHOIPJQLQRPTOUMVIVGU"},  // b
    {18, "PUNVJVHUGTFRFLGJHIJHNHPI"},  // c
    {19, "PVPA PUNVJVHUGTFRFLGJHIJHNHPI"},  // d
    {18, "OUMVIVGUFSFKGIIHMHOIPKPMFO"},  // e
    {12, "DHLH GVGDHBJALA"},  // f
    {19, "PHPYO[N\\L]I]G\\ PUNVJVHUGTFRFLGJHIJHNHPI"},  // g
    {19, "GVGA PVPKOIMHJHHIGJ"},  // h
    {10, "GVGH GAFBGCHBGAGC"},  // i
    {10, "GHGZF\\D]C] GAFBGCHBGAGC"},  // j
    {17, "GVGA INOV OHGP"},  // k
    {11, "JVHUGSGA"},  // l
    {28, "GVGH GJHIJHMHOIPKPV PKQISHVHXIYKYV"},  // m
    {19, "GHGV GJHIJHMHOIPKPV"},  // n
    {19, "JVHUGTFRFLGJHIJHMHOIPJQLQRPTOUMVJV"},  // o
    {19, "GHG] GIIHMHOIPJQLQRPTOUMVIVGU"},  // p
    {19, "PHP] PUNVJVHUGTFRFLGJHIJHNHPI"},  // q
    {13, "GVGH GLHJIIKHMH"},  // r
    {17, "FUHVLVNUOSORNPLOIOGNFLFKGIIHLHNI"},  // s
    {12, "DHLH GAGSHUJVLV"},  // t
    {19, "PHPV GHGSHUJVMVOUPT"},  // u
    {16, "EHJVOH"},  // v
    {22, "EHIVMLQVUH"},  // w
    {17, "EVPH EHPV"},  // x
    {16, "EHJV OHJVH[G\\E]"},  // y
    {17, "EHPHEVPV"},  // z
    {14, "M^L^J]I[IQHOFNHMIKIAJ?L>M>"},  // {
    {20, "L]L?"},  // |
    {14, "E^F^H]I[IQJOLNJMIKIAH?F>E>"},  // }
    {15, "DNEMGLKNMMNL"},  // ~
};
static_assert(std::size(glyphs) == 95);

enum class Kind { Text, Reference, Graphic, Body };
struct Segment {
    Vec2 a, b;
};
struct Object {
    std::string id, owner;
    Kind kind;
    double pen;
    std::vector<Segment> lines = {};
    Box box = {};
    std::vector<Vec2> solid = {};

    void add(Vec2 a, Vec2 b) {
        lines.push_back({a, b});
        box.add(a);
        box.add(b);
    }
};

struct Drawing {
    DrawingAudit report;
    std::vector<Object> objects;

    explicit Drawing(std::string scope) : report{std::move(scope), {}, {}} {}

    void text(const DrawingTextStyle& s, const std::string& value, Vec2 at, double angle,
              double ax, double ay, const std::string& owner = {}, bool reference = false) {
        if (value.empty()) return;
        const auto id = s.id + " " + value;
        if ((!s.face.empty() && s.face != "KiCad Font") || s.width <= 0 || s.height <= 0 ||
            s.thickness <= 0 || value.find("${") != std::string::npos ||
            value.find("^{") != std::string::npos || value.find("_{") != std::string::npos ||
            value.find("~{") != std::string::npos ||
            std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c > 126; })) {
            report.unavailable.push_back(id + ": font or glyph data unavailable " + s.face);
            return;
        }
        Object obj{id, owner, reference ? Kind::Reference : Kind::Text, s.thickness};
        double advance = 0;
        for (char c : value) advance += glyphs[c - 32].advance;
        // Pen allowance, line height and baseline offset of the KiCad stroke font.
        const double dx = (0.5 - ax) * (s.thickness / 0.76) - ax * advance * s.width / 21;
        const double dy = (0.5 - ay) * 1.17 * s.height + (0.415 + 1.0 / 21) * s.height - 0.052 * s.thickness;
        double cursor = 0;
        for (char c : value) {
            const auto& g = glyphs[c - 32];
            Vec2 prev{};
            bool down = false;
            for (std::size_t i = 0; i < g.paths.size();) {
                if (g.paths[i] == ' ') {
                    ++i;
                    down = false;
                    continue;
                }
                const auto x = dx + (cursor + g.paths[i++] - 'B') * s.width / 21;
                const auto y = dy + (g.paths[i++] - 'V') * s.height / 21;
                const auto point = at + rotate({s.mirror ? -x : x, y}, -angle);
                if (down) obj.add(prev, point);
                prev = point;
                down = true;
            }
            cursor += g.advance;
        }
        objects.push_back(std::move(obj));
    }

    DrawingAudit finish();
};

void arc(Object& o, Vec2 center, double r, double start = 0, double sweep = tau) {
    if (!(r > 0)) throw std::invalid_argument("Invalid radius");
    const int count = arc_chord_count(r, sweep, 0.0005, 4);
    const auto point = [&](double a) { return center + Vec2{r * std::cos(a), r * std::sin(a)}; };
    auto prev = point(start);
    for (int i = 1; i <= count; ++i) {
        auto next = point(start + sweep * i / count);
        o.add(prev, next);
        prev = next;
    }
}

std::string crop(const Object& a, const Object& b) {
    Box box = a.box;
    box.add(b.box);
    box = box.inflated(0.5 + std::max(a.pen, b.pen));
    std::ostringstream svg;
    svg.imbue(std::locale::classic());
    svg << std::setprecision(12) << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='" << box.x0 << ' '
        << box.y0 << ' ' << box.x1 - box.x0 << ' ' << box.y1 - box.y0
        << "' fill='none' stroke-linecap='round'>";
    for (const auto* o : {&a, &b}) {
        const char* color = o == &a ? "#006abb" : "#df4514";
        svg << "<path stroke='" << color << "' stroke-width='" << o->pen << "' opacity='0.75'";
        if (!o->solid.empty()) svg << " fill='" << color << "'";
        svg << " d='";
        for (const auto& l : o->lines) {
            if (o->solid.empty() || &l == &o->lines.front()) svg << 'M' << l.a.x << ' ' << l.a.y;
            svg << 'L' << l.b.x << ' ' << l.b.y;
        }
        svg << "'/>";
    }
    return svg.str() + "</svg>";
}

bool touches(const Object& a, const Object& b) {
    const double limit = (a.pen + b.pen) / 2;
    const auto box = a.box.inflated(limit);
    if (box.x0 > b.box.x1 || box.x1 < b.box.x0 || box.y0 > b.box.y1 || box.y1 < b.box.y0) return false;
    for (const auto& x : a.lines) {
        if (!b.solid.empty() && point_in_polygon(x.a, b.solid)) return true;
        for (const auto& y : b.lines)
            if (dist_segment_segment(x.a, x.b, y.a, y.b) <= limit) return true;
    }
    return false;
}

DrawingAudit Drawing::finish() {
    const bool fab = report.scope == "F.Fab" || report.scope == "B.Fab";
    for (const auto& a : objects) {
        if (a.kind != (fab ? Kind::Reference : Kind::Text)) continue;
        bool body = false;
        for (const auto& b : objects) {
            if (a.kind == b.kind && &a >= &b) continue;
            if (b.kind == Kind::Body) {
                if (b.owner != a.owner) continue;
                body = true;
            }
            if (touches(a, b)) report.collisions.push_back({a.id, b.id, crop(a, b)});
        }
        if (fab && !body) report.unavailable.push_back(a.id + ": body outline unavailable");
    }
    return std::move(report);
}

DrawingAudit sheet_audit(const schematic::Sheet& sheet, std::vector<DrawingBounds>* bounds = nullptr,
                         std::vector<schematic::Stroke>* glyph_strokes = nullptr) {
    Drawing d(sheet.path);
    d.report.unavailable = sheet.issues;
    for (const auto& t : sheet.texts)
        d.text(t.style, t.value, {t.at.x, t.at.y}, t.vertical ? 90 : 0, t.align_x, t.align_y);
    if (glyph_strokes) {
        for (const auto& obj : d.objects) {
            for (const auto& line : obj.lines) {
                schematic::Stroke stroke{schematic::Ink::Label, {{line.a.x, line.a.y}, {line.b.x, line.b.y}}, obj.pen};
                stroke.id = obj.id;
                glyph_strokes->push_back(std::move(stroke));
            }
        }
    }
    for (const auto& s : sheet.strokes) {
        if (s.ink != schematic::Ink::Symbol) continue;
        Object obj{s.id, {}, Kind::Graphic, s.width};
        if (s.radius > 0) {
            arc(obj, {s.points[0].x, s.points[0].y}, s.radius, s.start, s.end > s.start ? s.end - s.start : tau);
        } else {
            for (std::size_t i = 1; i < s.points.size(); ++i)
                obj.add({s.points[i - 1].x, s.points[i - 1].y}, {s.points[i].x, s.points[i].y});
        }
        // A background fill is paper. Only a solid graphic covers its interior.
        if (s.fill == schematic::Fill::Solid && obj.lines.size() >= 2) {
            const auto first = obj.lines.front().a, last = obj.lines.back().b;
            if (norm(last - first) > 1e-9) obj.add(last, first);
            for (const auto& line : obj.lines) obj.solid.push_back(line.a);
        }
        d.objects.push_back(std::move(obj));
    }
    if (bounds) {
        for (const auto& obj : d.objects) {
            if (obj.box.empty()) continue;
            const auto b = obj.box.inflated(obj.pen / 2);
            bounds->push_back({obj.id, b.x0, b.y0, b.x1, b.y1, obj.kind == Kind::Text});
        }
    }
    return d.finish();
}

const Node& required(const Node& n, std::string_view key) {
    const auto* p = n.find(key);
    if (!p) throw std::invalid_argument("Missing " + std::string(key));
    return *p;
}

Vec2 xy(const Node& n) { return {number(n, 1), number(n, 2)}; }
double angle(const Node& n) { return n.size() > 3 && !n.items[3].is_list ? number(n, 3) : 0; }

void outline(Object& body, const Node& n) {
    const auto& k = n.head();
    if (k == "fp_poly") {
        const auto points = required(n, "pts").find_all("xy");
        if (points.size() < 3) throw std::invalid_argument("Incomplete body polygon");
        auto last = xy(*points.back());
        for (auto* point : points) {
            body.add(last, xy(*point));
            last = xy(*point);
        }
        return;
    }
    const auto b = xy(required(n, "end"));
    if (k == "fp_circle") {
        const auto center = xy(required(n, "center"));
        return arc(body, center, norm(b - center));
    }
    const auto a = xy(required(n, "start"));
    if (k == "fp_rect") {
        body.add(a, {a.x, b.y});
        body.add({a.x, b.y}, b);
        body.add(b, {b.x, a.y});
        body.add({b.x, a.y}, a);
    } else if (k == "fp_line") {
        body.add(a, b);
    } else if (k == "fp_arc") {
        const Vec2 u = xy(required(n, "mid")) - a, v = b - a;
        const double d = 2 * cross(u, v);
        if (std::abs(d) < 1e-12) throw std::invalid_argument("Invalid body arc");
        const auto center = a + Vec2{dot(u, u) * v.y - dot(v, v) * u.y,
                                     dot(v, v) * u.x - dot(u, u) * v.x} * (1 / d);
        const auto phase = [&](Vec2 p) { return std::atan2(p.y - center.y, p.x - center.x); };
        const double start = phase(d > 0 ? a : b), end = phase(d > 0 ? b : a);
        arc(body, center, norm(a - center), start, end - start + (end < start ? tau : 0));
    } else {
        throw std::invalid_argument("Unsupported body graphic " + k);
    }
}

void fabrication(Drawing& d, const Node& parent) {
    const bool fp = parent.head() == "footprint";
    const auto owner = fp ? drawing_object_id(parent) : "";
    const auto* placement = fp ? parent.find("at") : nullptr;
    const auto world = [&](Vec2 p) {
        return placement ? xy(*placement) + rotate(p, -angle(*placement)) : p;
    };
    std::string ref;
    for (const auto* p : parent.find_all("property"))
        if (p->atom_at(1) == "Reference") ref = p->atom_at(2);
    for (const auto* p : parent.find_all("fp_text"))
        if (p->atom_at(1) == "reference" && ref.empty()) ref = p->atom_at(2);

    for (const auto& n : parent.items) {
        if (!n.is_list || field(n, "layer") != d.report.scope || flag(n, "hide") ||
            (n.find("effects") && flag(*n.find("effects"), "hide"))) continue;
        const auto& k = n.head();
        if (k == "fp_text" || k == "property" || k == "gr_text") {
            auto value = n.atom_at(k == "gr_text" ? 1 : 2);
            const bool variable = value == "${REFERENCE}" || value == "%R";
            const bool reference = fp && (variable || (k == "property" && n.atom_at(1) == "Reference") ||
                                          (k == "fp_text" && n.atom_at(1) == "reference"));
            if (variable && fp) value = ref;
            if (reference && value.empty()) {
                d.report.unavailable.push_back(owner + ": reference unavailable");
                continue;
            }
            const auto& at = required(n, "at");
            auto style = drawing_text_style(n, owner, false);
            const auto* eff = n.find("effects");
            const auto* j = eff ? eff->find("justify") : nullptr;
            const auto align = [&](const char* low, const char* high) {
                return j && flag(*j, low) ? 0.0 : j && flag(*j, high) ? 1.0 : 0.5;
            };
            // KiCad saves the anchor in footprint coordinates and the text angle in board coordinates.
            d.text(style, value, world(xy(at)), angle(at), align("left", "right"), align("top", "bottom"),
                   owner, reference);
        } else if (fp && k.starts_with("fp_")) {
            Object body{drawing_object_id(n, owner), owner, Kind::Body, 0.1};
            try {
                const auto* stroke = n.find("stroke");
                if (const auto* w = (stroke ? stroke : &n)->find("width")) body.pen = number(*w, 1);
                if (body.pen < 0) throw std::invalid_argument("Invalid outline width");
                Object local = body;
                outline(local, n);
                for (const auto& line : local.lines)
                    if (norm(line.b - line.a) > 0) body.add(world(line.a), world(line.b));
                if (body.lines.empty()) throw std::invalid_argument("Empty body graphic");
                d.objects.push_back(std::move(body));
            } catch (const std::exception& e) {
                d.report.unavailable.push_back(body.id + ": body outline unavailable: " + e.what());
            }
        } else if (k == "gr_text_box") {
            d.report.unavailable.push_back(drawing_object_id(n) + ": text box unavailable");
        }
    }
}

std::string quote(std::string_view s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : s) {
        if (c < 32) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        else {
            if (c == '"' || c == '\\') out << '\\';
            out << c;
        }
    }
    return out.str() + '"';
}
}  // namespace

DrawingAudit audit_sheet(const schematic::Sheet& sheet, std::vector<DrawingBounds>& bounds,
                         std::vector<schematic::Stroke>* glyph_strokes) {
    return sheet_audit(sheet, &bounds, glyph_strokes);
}

TextCollisionAudit audit_text_collisions(const std::filesystem::path& input) {
    TextCollisionAudit result;
    if (input.extension() == ".kicad_sch") {
        schematic::Viewer viewer;
        viewer.open(input);
        for (const auto& sheet : viewer.sheets()) {
            result.drawings.push_back(sheet_audit(sheet));
            if (!sheet.file.empty()) result.inputs.push_back(sheet.file);
        }
    } else if (input.extension() == ".kicad_pcb") {
        std::ifstream in(input, std::ios::binary);
        if (!in) throw std::runtime_error("Cannot open board");
        const auto root = parse_kicad_sexpr(std::string(std::istreambuf_iterator<char>(in), {}));
        if (root.head() != "kicad_pcb") throw std::invalid_argument("Expected a KiCad board");
        result.inputs.push_back(input);
        for (const auto* layer : {"F.Fab", "B.Fab"}) {
            Drawing face(layer);
            for (const auto* fp : root.find_all("footprint")) fabrication(face, *fp);
            fabrication(face, root);
            result.drawings.push_back(face.finish());
        }
    } else {
        throw std::invalid_argument("Expected .kicad_sch or .kicad_pcb");
    }
    return result;
}

bool TextCollisionAudit::passed() const {
    return !drawings.empty() && std::all_of(drawings.begin(), drawings.end(), [](const auto& d) {
        return d.collisions.empty() && d.unavailable.empty();
    });
}

std::string TextCollisionAudit::json() const {
    std::ostringstream out;
    out << "{\"passed\":" << (passed() ? "true" : "false") << ",\"drawings\":[";
    for (const auto& d : drawings) {
        if (&d != &drawings.front()) out << ',';
        out << "{\"scope\":" << quote(d.scope) << ",\"unavailable\":[";
        for (const auto& message : d.unavailable) {
            if (&message != &d.unavailable.front()) out << ',';
            out << quote(message);
        }
        out << "],\"collisions\":[";
        for (const auto& pair : d.collisions) {
            if (&pair != &d.collisions.front()) out << ',';
            out << "{\"first\":" << quote(pair.first) << ",\"second\":" << quote(pair.second)
                << ",\"svg\":" << quote(pair.svg) << '}';
        }
        out << "]}";
    }
    return out.str() + "]}\n";
}

}  // namespace kr
