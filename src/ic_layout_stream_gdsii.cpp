// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ic_layout_stream.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ic_stream {
namespace {

// GDSII record type/data-type 16-bit headers (big-endian).
constexpr std::uint16_t kRecHeader = 0x0002;
constexpr std::uint16_t kRecBgnLib = 0x0102;
constexpr std::uint16_t kRecLibName = 0x0206;
constexpr std::uint16_t kRecUnits = 0x0305;
constexpr std::uint16_t kRecEndLib = 0x0400;
constexpr std::uint16_t kRecBgnStr = 0x0502;
constexpr std::uint16_t kRecStrName = 0x0606;
constexpr std::uint16_t kRecEndStr = 0x0700;
constexpr std::uint16_t kRecBoundary = 0x0800;
constexpr std::uint16_t kRecPath = 0x0900;
constexpr std::uint16_t kRecSref = 0x0A00;
constexpr std::uint16_t kRecAref = 0x0B00;
constexpr std::uint16_t kRecText = 0x0C00;
constexpr std::uint16_t kRecLayer = 0x0D02;
constexpr std::uint16_t kRecDatatype = 0x0E02;
constexpr std::uint16_t kRecWidth = 0x0F03;
constexpr std::uint16_t kRecXy = 0x1003;
constexpr std::uint16_t kRecEndEl = 0x1100;
constexpr std::uint16_t kRecSname = 0x1206;
constexpr std::uint16_t kRecColRow = 0x1302;
constexpr std::uint16_t kRecTextType = 0x1602;
constexpr std::uint16_t kRecPresentation = 0x1701;
constexpr std::uint16_t kRecString = 0x1906;
constexpr std::uint16_t kRecStrans = 0x1A01;
constexpr std::uint16_t kRecMag = 0x1B05;
constexpr std::uint16_t kRecAngle = 0x1C05;
constexpr std::uint16_t kRecPathType = 0x2102;
constexpr std::uint16_t kRecElFlags = 0x2601;
constexpr std::uint16_t kRecPropAttr = 0x2B02;
constexpr std::uint16_t kRecPropValue = 0x2C06;
constexpr std::uint16_t kRecBox = 0x2D00;
constexpr std::uint16_t kRecBoxType = 0x2E02;
constexpr std::uint16_t kRecPlex = 0x2F03;
constexpr std::uint16_t kRecBgnExtn = 0x3003;
constexpr std::uint16_t kRecEndExtn = 0x3103;

constexpr std::uint16_t kStransMirrorX = 0x8000;

bool fits_int32(std::int64_t v) {
    return v >= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) &&
           v <= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max());
}

double normalize_angle_deg(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::fabs(a - 360.0) < 1e-9 || std::fabs(a) < 1e-9) a = 0.0;
    return a;
}

void push_u16_be(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
    out.push_back(static_cast<char>(v & 0xFFu));
}

void push_i16_be(std::string& out, std::int16_t v) {
    push_u16_be(out, static_cast<std::uint16_t>(v));
}

void push_i32_be(std::string& out, std::int32_t v) {
    const std::uint32_t u = static_cast<std::uint32_t>(v);
    out.push_back(static_cast<char>((u >> 24) & 0xFFu));
    out.push_back(static_cast<char>((u >> 16) & 0xFFu));
    out.push_back(static_cast<char>((u >> 8) & 0xFFu));
    out.push_back(static_cast<char>(u & 0xFFu));
}

bool encode_ibm_real8(double val, std::array<std::uint8_t, 8>& out) {
    out.fill(0);
    if (!std::isfinite(val)) return false;
    if (val == 0.0) return true;

    const bool neg = val < 0.0;
    double mag = std::fabs(val);
    int exp = 64;
    while (mag >= 1.0) {
        mag /= 16.0;
        ++exp;
    }
    while (mag < 0.0625) {
        mag *= 16.0;
        --exp;
    }
    constexpr double kScale = 72057594037927936.0;  // 2^56
    std::uint64_t mant = static_cast<std::uint64_t>(std::llround(mag * kScale));
    if (mant >= (1ULL << 56)) {
        mant >>= 4;
        ++exp;
    }
    if (exp < 0 || exp > 127) return false;
    out[0] = static_cast<std::uint8_t>((neg ? 0x80u : 0x00u) | static_cast<unsigned>(exp & 0x7F));
    for (int i = 0; i < 7; ++i) {
        out[static_cast<std::size_t>(7 - i)] = static_cast<std::uint8_t>((mant >> (8 * i)) & 0xFFu);
    }
    return true;
}

double decode_ibm_real8(const std::uint8_t* b) {
    bool all_zero = true;
    for (int i = 0; i < 8; ++i) {
        if (b[i] != 0) {
            all_zero = false;
            break;
        }
    }
    if (all_zero) return 0.0;
    const bool neg = (b[0] & 0x80u) != 0;
    const int exp = static_cast<int>(b[0] & 0x7Fu) - 64;
    std::uint64_t mant = 0;
    for (int i = 1; i < 8; ++i) {
        mant = (mant << 8) | static_cast<std::uint64_t>(b[i]);
    }
    const double val = std::ldexp(static_cast<double>(mant), 4 * exp - 56);
    return neg ? -val : val;
}

std::uint16_t read_u16_be(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::int16_t read_i16_be(const std::uint8_t* p) {
    return static_cast<std::int16_t>(read_u16_be(p));
}

std::int32_t read_i32_be(const std::uint8_t* p) {
    const std::uint32_t u = (static_cast<std::uint32_t>(p[0]) << 24) |
                            (static_cast<std::uint32_t>(p[1]) << 16) |
                            (static_cast<std::uint32_t>(p[2]) << 8) |
                            static_cast<std::uint32_t>(p[3]);
    return static_cast<std::int32_t>(u);
}

void write_empty_rec(std::string& out, std::uint16_t rec) {
    push_u16_be(out, 4);
    push_u16_be(out, rec);
}

void write_i16_rec(std::string& out, std::uint16_t rec, std::int16_t v) {
    push_u16_be(out, 6);
    push_u16_be(out, rec);
    push_i16_be(out, v);
}

void write_i32_rec(std::string& out, std::uint16_t rec, std::int32_t v) {
    push_u16_be(out, 8);
    push_u16_be(out, rec);
    push_i32_be(out, v);
}

bool write_string_rec(std::string& out, std::uint16_t rec, std::string_view s) {
    const std::size_t padded = s.size() + (s.size() & 1u);
    if (padded + 4 > 0xFFFEu) return false;
    push_u16_be(out, static_cast<std::uint16_t>(padded + 4));
    push_u16_be(out, rec);
    out.append(s.data(), s.size());
    if ((s.size() & 1u) != 0) out.push_back('\0');
    return true;
}

void write_timestamp_rec(std::string& out, std::uint16_t rec) {
    // Deterministic fixed timestamp: 2026-01-01 00:00:00 (modified + accessed)
    push_u16_be(out, 28);
    push_u16_be(out, rec);
    static constexpr std::array<std::int16_t, 12> kStamp = {
        2026, 1, 1, 0, 0, 0, 2026, 1, 1, 0, 0, 0};
    for (std::int16_t v : kStamp) push_i16_be(out, v);
}

bool write_real8_rec(std::string& out, std::uint16_t rec, double v) {
    std::array<std::uint8_t, 8> enc{};
    if (!encode_ibm_real8(v, enc)) return false;
    push_u16_be(out, 12);
    push_u16_be(out, rec);
    out.append(reinterpret_cast<const char*>(enc.data()), 8);
    return true;
}

bool write_xy_rec(std::string& out, const std::vector<StreamPoint>& pts) {
    const std::size_t payload = pts.size() * 8;
    if (payload + 4 > 0xFFFEu) return false;
    push_u16_be(out, static_cast<std::uint16_t>(payload + 4));
    push_u16_be(out, kRecXy);
    for (const StreamPoint& p : pts) {
        if (!fits_int32(p.x) || !fits_int32(p.y)) return false;
        push_i32_be(out, static_cast<std::int32_t>(p.x));
        push_i32_be(out, static_cast<std::int32_t>(p.y));
    }
    return true;
}

bool write_strans_block(std::string& out, const StreamTransform& tf) {
    const double angle = normalize_angle_deg(tf.angle_deg);
    const bool has_mag = std::fabs(tf.magnification - 1.0) > 1e-12;
    const bool has_angle = std::fabs(angle) > 1e-9;
    if (!tf.mirror_x && !has_mag && !has_angle) return true;

    const std::uint16_t bits = tf.mirror_x ? kStransMirrorX : 0u;
    push_u16_be(out, 6);
    push_u16_be(out, kRecStrans);
    push_u16_be(out, bits);
    if (has_mag) {
        if (!write_real8_rec(out, kRecMag, tf.magnification)) return false;
    }
    if (has_angle) {
        if (!write_real8_rec(out, kRecAngle, angle)) return false;
    }
    return true;
}

std::string trim_gds_string(const std::uint8_t* data, std::size_t len) {
    while (len > 0 && data[len - 1] == 0) --len;
    return std::string(reinterpret_cast<const char*>(data), len);
}

bool mul_add_i64_checked(std::int64_t base,
                         std::int64_t count,
                         std::int64_t step,
                         std::int64_t& out) {
    const __int128 prod = static_cast<__int128>(count) * static_cast<__int128>(step);
    const __int128 sum = static_cast<__int128>(base) + prod;
    if (sum < static_cast<__int128>(std::numeric_limits<std::int32_t>::min()) ||
        sum > static_cast<__int128>(std::numeric_limits<std::int32_t>::max())) {
        return false;
    }
    out = static_cast<std::int64_t>(sum);
    return true;
}

}  // namespace

StreamWriteResult write_gdsii_bytes(const StreamLibrary& library, std::int64_t grid_step_dbu) {
    StreamWriteResult res;
    res.format = StreamFormat::Gdsii;
    res.findings = validate_stream_library(library, StreamFormat::Gdsii, grid_step_dbu);
    if (!res.findings.empty()) return res;

    std::string out;
    out.reserve(4096);

    write_i16_rec(out, kRecHeader, 600);
    write_timestamp_rec(out, kRecBgnLib);
    (void)write_string_rec(out, kRecLibName, library.name.empty() ? "HYPERROUTE_IC" : library.name);

    // UNITS: real8[0] = DBU in user units, real8[1] = DBU in meters.
    const double dbu_in_user = 1.0 / (static_cast<double>(library.dbu_per_um) * library.user_unit_um);
    const double dbu_in_m = 1e-6 / static_cast<double>(library.dbu_per_um);
    std::array<std::uint8_t, 8> u0{};
    std::array<std::uint8_t, 8> u1{};
    (void)encode_ibm_real8(dbu_in_user, u0);
    (void)encode_ibm_real8(dbu_in_m, u1);
    push_u16_be(out, 20);
    push_u16_be(out, kRecUnits);
    out.append(reinterpret_cast<const char*>(u0.data()), 8);
    out.append(reinterpret_cast<const char*>(u1.data()), 8);

    // Deterministic cell order: sorted by cell name.
    std::vector<const StreamCell*> ordered_cells;
    ordered_cells.reserve(library.cells.size());
    for (const auto& cell : library.cells) ordered_cells.push_back(&cell);
    std::sort(ordered_cells.begin(), ordered_cells.end(),
              [](const StreamCell* a, const StreamCell* b) { return a->name < b->name; });

    for (const StreamCell* cell : ordered_cells) {
        write_timestamp_rec(out, kRecBgnStr);
        (void)write_string_rec(out, kRecStrName, cell->name);

        // BOUNDARY elements
        for (const StreamPolygon& poly : cell->polygons) {
            std::vector<StreamPoint> closed = poly.points;
            if (closed.front() != closed.back()) closed.push_back(closed.front());
            write_empty_rec(out, kRecBoundary);
            write_i16_rec(out, kRecLayer, static_cast<std::int16_t>(poly.layer));
            write_i16_rec(out, kRecDatatype, static_cast<std::int16_t>(poly.datatype));
            if (!write_xy_rec(out, closed)) {
                res.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell->name, "BOUNDARY", "polygon XY overflow or too many vertices"});
                return res;
            }
            write_empty_rec(out, kRecEndEl);
        }

        // PATH elements
        for (const StreamPath& path : cell->paths) {
            write_empty_rec(out, kRecPath);
            write_i16_rec(out, kRecLayer, static_cast<std::int16_t>(path.layer));
            write_i16_rec(out, kRecDatatype, static_cast<std::int16_t>(path.datatype));
            std::int16_t pt = 0;
            if (path.end_type == PathEndType::Round) pt = 1;
            else if (path.end_type == PathEndType::HalfWidth) pt = 2;
            write_i16_rec(out, kRecPathType, pt);
            write_i32_rec(out, kRecWidth, static_cast<std::int32_t>(path.width_dbu));
            (void)write_xy_rec(out, path.points);
            write_empty_rec(out, kRecEndEl);
        }

        // SREF elements
        for (const StreamInstance& inst : cell->instances) {
            write_empty_rec(out, kRecSref);
            (void)write_string_rec(out, kRecSname, inst.cell_name);
            (void)write_strans_block(out, inst.transform);
            (void)write_xy_rec(out, {{inst.transform.x_dbu, inst.transform.y_dbu}});
            write_empty_rec(out, kRecEndEl);
        }

        // AREF elements
        for (const StreamArrayRef& arr : cell->arrays) {
            std::int64_t col_end_x = 0, col_end_y = 0, row_end_x = 0, row_end_y = 0;
            if (!mul_add_i64_checked(arr.transform.x_dbu, arr.cols, arr.col_step_x_dbu, col_end_x) ||
                !mul_add_i64_checked(arr.transform.y_dbu, arr.cols, arr.col_step_y_dbu, col_end_y) ||
                !mul_add_i64_checked(arr.transform.x_dbu, arr.rows, arr.row_step_x_dbu, row_end_x) ||
                !mul_add_i64_checked(arr.transform.y_dbu, arr.rows, arr.row_step_y_dbu, row_end_y)) {
                res.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell->name, "AREF", "AREF endpoint overflows GDSII int32"});
                return res;
            }
            write_empty_rec(out, kRecAref);
            (void)write_string_rec(out, kRecSname, arr.cell_name);
            (void)write_strans_block(out, arr.transform);
            push_u16_be(out, 8);
            push_u16_be(out, kRecColRow);
            push_i16_be(out, static_cast<std::int16_t>(arr.cols));
            push_i16_be(out, static_cast<std::int16_t>(arr.rows));
            const std::vector<StreamPoint> pts = {
                {arr.transform.x_dbu, arr.transform.y_dbu},
                {col_end_x, col_end_y},
                {row_end_x, row_end_y},
            };
            (void)write_xy_rec(out, pts);
            write_empty_rec(out, kRecEndEl);
        }

        // TEXT elements
        for (const StreamText& txt : cell->texts) {
            write_empty_rec(out, kRecText);
            write_i16_rec(out, kRecLayer, static_cast<std::int16_t>(txt.layer));
            write_i16_rec(out, kRecTextType, static_cast<std::int16_t>(txt.texttype));
            (void)write_strans_block(out, txt.transform);
            (void)write_xy_rec(out, {{txt.transform.x_dbu, txt.transform.y_dbu}});
            (void)write_string_rec(out, kRecString, txt.text);
            write_empty_rec(out, kRecEndEl);
        }

        write_empty_rec(out, kRecEndStr);
    }

    write_empty_rec(out, kRecEndLib);

    res.ok = true;
    res.stream_sha256 = kr::input_sha256(out);
    res.stats = compute_stream_stats(library);
    res.bytes = std::move(out);
    return res;
}

StreamReadResult read_gdsii_bytes(std::string_view bytes) {
    StreamReadResult res;
    res.format = StreamFormat::Gdsii;
    res.stream_bytes = bytes.size();
    res.stream_sha256 = kr::input_sha256(bytes);

    auto fail = [&](FindingCode code, const std::string& cell, const std::string& subject,
                    const std::string& msg) -> StreamReadResult {
        res.ok = false;
        res.findings.push_back({code, FindingSeverity::Error, cell, subject, msg});
        return res;
    };

    if (bytes.size() < 4) {
        return fail(FindingCode::TruncatedStream, "", "HEADER",
                    "GDSII stream is shorter than a 4-byte record header");
    }
    if (bytes.size() > kMaxStreamBytes) {
        return fail(FindingCode::CorruptedStream, "", "stream",
                    "GDSII stream exceeds maximum allowed size");
    }

    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
    std::size_t pos = 0;

    bool seen_header = false;
    bool seen_bgnlib = false;
    bool seen_units = false;
    bool seen_endlib = false;
    bool in_struct = false;
    StreamCell cur_cell;
    bool cur_cell_named = false;

    enum class ElKind { None, Boundary, Path, Sref, Aref, Text, Box };
    ElKind el_kind = ElKind::None;
    std::int32_t el_layer = -1;
    std::int32_t el_dtype = -1;
    std::int32_t el_pathtype = 0;
    std::int64_t el_width = 0;
    bool el_has_width = false;
    std::string el_sname;
    std::string el_text;
    bool el_has_colrow = false;
    std::int32_t el_cols = 1;
    std::int32_t el_rows = 1;
    StreamTransform el_tf;
    std::vector<StreamPoint> el_xy;

    auto reset_el = [&]() {
        el_kind = ElKind::None;
        el_layer = -1;
        el_dtype = -1;
        el_pathtype = 0;
        el_width = 0;
        el_has_width = false;
        el_sname.clear();
        el_text.clear();
        el_has_colrow = false;
        el_cols = 1;
        el_rows = 1;
        el_tf = StreamTransform{};
        el_xy.clear();
    };

    while (pos < bytes.size()) {
        if (seen_endlib) {
            for (; pos < bytes.size(); ++pos) {
                if (data[pos] != 0) {
                    return fail(FindingCode::CorruptedStream, "", "ENDLIB",
                                "unexpected non-zero bytes after GDSII ENDLIB");
                }
            }
            break;
        }
        if (bytes.size() - pos < 4) {
            return fail(FindingCode::TruncatedStream, cur_cell.name, "record",
                        "truncated 4-byte GDSII record header");
        }
        const std::uint16_t rec_len = read_u16_be(data + pos);
        const std::uint16_t rec_code = read_u16_be(data + pos + 2);
        if (rec_len < 4 || (rec_len & 1u) != 0) {
            return fail(FindingCode::CorruptedStream, cur_cell.name, "record",
                        "invalid GDSII record length (must be >= 4 and even)");
        }
        if (pos + rec_len > bytes.size()) {
            return fail(FindingCode::TruncatedStream, cur_cell.name, "record",
                        "GDSII record payload extends past end of stream");
        }
        const std::uint8_t* payload = data + pos + 4;
        const std::size_t plen = static_cast<std::size_t>(rec_len - 4);
        pos += rec_len;

        switch (rec_code) {
            case kRecHeader:
                if (plen != 2) {
                    return fail(FindingCode::CorruptedStream, "", "HEADER",
                                "GDSII HEADER must have 2-byte payload");
                }
                seen_header = true;
                break;

            case kRecBgnLib:
                if (plen != 24) {
                    return fail(FindingCode::CorruptedStream, "", "BGNLIB",
                                "GDSII BGNLIB must have 24-byte timestamp payload");
                }
                seen_bgnlib = true;
                break;

            case kRecLibName:
                if (!seen_bgnlib) {
                    return fail(FindingCode::CorruptedStream, "", "LIBNAME",
                                "LIBNAME appeared before BGNLIB");
                }
                res.library.name = trim_gds_string(payload, plen);
                break;

            case kRecUnits: {
                if (plen != 16) {
                    return fail(FindingCode::CorruptedStream, "", "UNITS",
                                "GDSII UNITS must have 16-byte payload");
                }
                const double dbu_in_user = decode_ibm_real8(payload);
                const double dbu_in_m = decode_ibm_real8(payload + 8);
                if (!std::isfinite(dbu_in_user) || dbu_in_user <= 0.0 ||
                    !std::isfinite(dbu_in_m) || dbu_in_m <= 0.0) {
                    return fail(FindingCode::PrecisionOrOverflow, "", "UNITS",
                                "GDSII UNITS contain non-positive or non-finite values");
                }
                const double dbu_per_um_d = 1e-6 / dbu_in_m;
                if (!std::isfinite(dbu_per_um_d) || dbu_per_um_d < 1.0 ||
                    dbu_per_um_d > 1e12) {
                    return fail(FindingCode::PrecisionOrOverflow, "", "UNITS",
                                "GDSII DBU/um value out of representable integer range");
                }
                const std::int64_t dbu_per_um = static_cast<std::int64_t>(std::llround(dbu_per_um_d));
                if (dbu_per_um <= 0 ||
                    std::fabs(dbu_per_um_d - static_cast<double>(dbu_per_um)) / dbu_per_um_d > 1e-5) {
                    return fail(FindingCode::PrecisionOrOverflow, "", "UNITS",
                                "GDSII DBU/um is not an exact integer grid resolution");
                }
                res.library.dbu_per_um = dbu_per_um;
                res.library.user_unit_um = (dbu_in_m / dbu_in_user) * 1e6;
                seen_units = true;
                break;
            }

            case kRecEndLib:
                if (plen != 0 || in_struct || el_kind != ElKind::None) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "ENDLIB",
                                "unexpected ENDLIB while structure or element is still open");
                }
                seen_endlib = true;
                break;

            case kRecBgnStr:
                if (!seen_bgnlib || in_struct || plen != 24) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "BGNSTR",
                                "malformed or nested GDSII BGNSTR");
                }
                in_struct = true;
                cur_cell = StreamCell{};
                cur_cell_named = false;
                break;

            case kRecStrName:
                if (!in_struct || el_kind != ElKind::None) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "STRNAME",
                                "STRNAME outside structure header");
                }
                cur_cell.name = trim_gds_string(payload, plen);
                if (cur_cell.name.empty()) {
                    return fail(FindingCode::CorruptedStream, "", "STRNAME",
                                "empty GDSII structure name");
                }
                cur_cell_named = true;
                break;

            case kRecEndStr:
                if (!in_struct || !cur_cell_named || el_kind != ElKind::None || plen != 0) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "ENDSTR",
                                "malformed GDSII ENDSTR");
                }
                res.library.cells.push_back(std::move(cur_cell));
                cur_cell = StreamCell{};
                in_struct = false;
                cur_cell_named = false;
                break;

            case kRecBoundary:
            case kRecPath:
            case kRecSref:
            case kRecAref:
            case kRecText:
            case kRecBox:
                if (!in_struct || el_kind != ElKind::None || plen != 0) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "element",
                                "nested or out-of-structure GDSII element");
                }
                reset_el();
                if (rec_code == kRecBoundary) el_kind = ElKind::Boundary;
                else if (rec_code == kRecPath) el_kind = ElKind::Path;
                else if (rec_code == kRecSref) el_kind = ElKind::Sref;
                else if (rec_code == kRecAref) el_kind = ElKind::Aref;
                else if (rec_code == kRecText) el_kind = ElKind::Text;
                else el_kind = ElKind::Box;
                break;

            case kRecLayer:
                if (el_kind == ElKind::None || plen != 2) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "LAYER",
                                "invalid LAYER record");
                }
                el_layer = read_i16_be(payload);
                if (el_layer < 0) {
                    return fail(FindingCode::UnmappedLayerDatatype, cur_cell.name, "LAYER",
                                "negative GDSII layer number");
                }
                break;

            case kRecDatatype:
            case kRecTextType:
            case kRecBoxType:
                if (el_kind == ElKind::None || plen != 2) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "DATATYPE",
                                "invalid DATATYPE/TEXTTYPE/BOXTYPE record");
                }
                el_dtype = read_i16_be(payload);
                if (el_dtype < 0) {
                    return fail(FindingCode::UnmappedLayerDatatype, cur_cell.name, "DATATYPE",
                                "negative GDSII datatype/texttype number");
                }
                break;

            case kRecPathType:
                if (el_kind != ElKind::Path || plen != 2) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "PATHTYPE",
                                "invalid PATHTYPE record");
                }
                el_pathtype = read_i16_be(payload);
                break;

            case kRecWidth:
                if (el_kind == ElKind::None || plen != 4) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "WIDTH",
                                "invalid WIDTH record");
                }
                el_width = read_i32_be(payload);
                el_has_width = true;
                break;

            case kRecSname:
                if ((el_kind != ElKind::Sref && el_kind != ElKind::Aref) || plen == 0) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "SNAME",
                                "invalid SNAME record");
                }
                el_sname = trim_gds_string(payload, plen);
                break;

            case kRecString:
                if (el_kind != ElKind::Text) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "STRING",
                                "STRING outside TEXT element");
                }
                el_text = trim_gds_string(payload, plen);
                break;

            case kRecColRow:
                if (el_kind != ElKind::Aref || plen != 4) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "COLROW",
                                "invalid COLROW record");
                }
                el_cols = read_i16_be(payload);
                el_rows = read_i16_be(payload + 2);
                el_has_colrow = true;
                if (el_cols <= 0 || el_rows <= 0) {
                    return fail(FindingCode::PrecisionOrOverflow, cur_cell.name, "COLROW",
                                "non-positive AREF columns or rows");
                }
                break;

            case kRecStrans:
                if (el_kind == ElKind::None || plen != 2) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "STRANS",
                                "invalid STRANS record");
                }
                el_tf.mirror_x = (read_u16_be(payload) & kStransMirrorX) != 0;
                break;

            case kRecMag:
                if (el_kind == ElKind::None || plen != 8) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "MAG",
                                "invalid MAG record");
                }
                el_tf.magnification = decode_ibm_real8(payload);
                if (!std::isfinite(el_tf.magnification) || el_tf.magnification <= 0.0) {
                    return fail(FindingCode::PrecisionOrOverflow, cur_cell.name, "MAG",
                                "non-positive or non-finite MAG value");
                }
                break;

            case kRecAngle:
                if (el_kind == ElKind::None || plen != 8) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "ANGLE",
                                "invalid ANGLE record");
                }
                el_tf.angle_deg = normalize_angle_deg(decode_ibm_real8(payload));
                break;

            case kRecXy: {
                if (el_kind == ElKind::None || plen == 0 || (plen % 8) != 0) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "XY",
                                "invalid XY record length");
                }
                const std::size_t n = plen / 8;
                el_xy.reserve(el_xy.size() + n);
                for (std::size_t i = 0; i < n; ++i) {
                    el_xy.push_back({read_i32_be(payload + i * 8),
                                     read_i32_be(payload + i * 8 + 4)});
                }
                break;
            }

            case kRecEndEl:
                if (el_kind == ElKind::None || plen != 0) {
                    return fail(FindingCode::CorruptedStream, cur_cell.name, "ENDEL",
                                "ENDEL without matching element");
                }
                switch (el_kind) {
                    case ElKind::Boundary:
                    case ElKind::Box: {
                        if (el_layer < 0 || el_dtype < 0) {
                            return fail(FindingCode::UnmappedLayerDatatype, cur_cell.name,
                                        "BOUNDARY", "missing layer or datatype on BOUNDARY");
                        }
                        if (el_xy.size() < 4 || el_xy.front() != el_xy.back()) {
                            return fail(FindingCode::CorruptedStream, cur_cell.name, "BOUNDARY",
                                        "BOUNDARY XY ring is unclosed or has < 4 vertices");
                        }
                        StreamPolygon poly;
                        poly.layer = el_layer;
                        poly.datatype = el_dtype;
                        poly.points.assign(el_xy.begin(), el_xy.end() - 1);
                        cur_cell.polygons.push_back(std::move(poly));
                        break;
                    }
                    case ElKind::Path: {
                        if (el_layer < 0 || el_dtype < 0) {
                            return fail(FindingCode::UnmappedLayerDatatype, cur_cell.name, "PATH",
                                        "missing layer or datatype on PATH");
                        }
                        if (!el_has_width || el_width <= 0 || el_xy.size() < 2) {
                            return fail(FindingCode::CorruptedStream, cur_cell.name, "PATH",
                                        "PATH missing positive width or >= 2 vertices");
                        }
                        StreamPath path;
                        path.layer = el_layer;
                        path.datatype = el_dtype;
                        path.width_dbu = el_width;
                        if (el_pathtype == 1) path.end_type = PathEndType::Round;
                        else if (el_pathtype == 2) path.end_type = PathEndType::HalfWidth;
                        else path.end_type = PathEndType::Flush;
                        path.points = std::move(el_xy);
                        cur_cell.paths.push_back(std::move(path));
                        break;
                    }
                    case ElKind::Sref: {
                        if (el_sname.empty() || el_xy.size() != 1) {
                            return fail(FindingCode::CorruptedStream, cur_cell.name, "SREF",
                                        "SREF missing SNAME or single origin XY");
                        }
                        el_tf.x_dbu = el_xy[0].x;
                        el_tf.y_dbu = el_xy[0].y;
                        cur_cell.instances.push_back({std::move(el_sname), el_tf});
                        break;
                    }
                    case ElKind::Aref: {
                        if (el_sname.empty() || !el_has_colrow || el_xy.size() != 3) {
                            return fail(FindingCode::CorruptedStream, cur_cell.name, "AREF",
                                        "AREF missing SNAME, COLROW, or 3 XY points");
                        }
                        const std::int64_t cdx = el_xy[1].x - el_xy[0].x;
                        const std::int64_t cdy = el_xy[1].y - el_xy[0].y;
                        const std::int64_t rdx = el_xy[2].x - el_xy[0].x;
                        const std::int64_t rdy = el_xy[2].y - el_xy[0].y;
                        if ((cdx % el_cols) != 0 || (cdy % el_cols) != 0 ||
                            (rdx % el_rows) != 0 || (rdy % el_rows) != 0) {
                            return fail(FindingCode::PrecisionOrOverflow, cur_cell.name, "AREF",
                                        "AREF pitch is not an exact integer multiple of DBU");
                        }
                        el_tf.x_dbu = el_xy[0].x;
                        el_tf.y_dbu = el_xy[0].y;
                        StreamArrayRef arr;
                        arr.cell_name = std::move(el_sname);
                        arr.transform = el_tf;
                        arr.cols = el_cols;
                        arr.rows = el_rows;
                        arr.col_step_x_dbu = cdx / el_cols;
                        arr.col_step_y_dbu = cdy / el_cols;
                        arr.row_step_x_dbu = rdx / el_rows;
                        arr.row_step_y_dbu = rdy / el_rows;
                        cur_cell.arrays.push_back(std::move(arr));
                        break;
                    }
                    case ElKind::Text: {
                        if (el_layer < 0 || el_dtype < 0 || el_xy.size() != 1) {
                            return fail(FindingCode::CorruptedStream, cur_cell.name, "TEXT",
                                        "TEXT missing layer/texttype or single XY");
                        }
                        el_tf.x_dbu = el_xy[0].x;
                        el_tf.y_dbu = el_xy[0].y;
                        cur_cell.texts.push_back({el_layer, el_dtype, std::move(el_text), el_tf});
                        break;
                    }
                    case ElKind::None:
                        break;
                }
                reset_el();
                break;

            case kRecPresentation:
            case kRecElFlags:
            case kRecPropAttr:
            case kRecPropValue:
            case kRecPlex:
            case kRecBgnExtn:
            case kRecEndExtn:
                break;

            default:
                return fail(FindingCode::CorruptedStream, cur_cell.name, "record",
                            "unknown or unsupported GDSII record code");
        }
    }

    if (!seen_header || !seen_bgnlib || !seen_units || !seen_endlib || in_struct) {
        return fail(FindingCode::TruncatedStream, cur_cell.name, "ENDLIB",
                    "incomplete GDSII stream (missing HEADER, BGNLIB, UNITS, or ENDLIB)");
    }

    // Infer top cell(s) when reading raw stream: unique root not referenced by any SREF/AREF.
    std::set<std::string> referenced;
    for (const auto& cell : res.library.cells) {
        for (const auto& inst : cell.instances) referenced.insert(inst.cell_name);
        for (const auto& arr : cell.arrays) referenced.insert(arr.cell_name);
    }
    std::vector<std::string> roots;
    for (const auto& cell : res.library.cells) {
        if (!referenced.contains(cell.name)) roots.push_back(cell.name);
    }
    std::sort(roots.begin(), roots.end());
    if (roots.size() == 1) {
        res.library.top_cell = roots.front();
    } else if (!roots.empty()) {
        res.library.top_cell = roots.front();
    } else if (!res.library.cells.empty()) {
        res.library.top_cell = res.library.cells.front().name;
    }

    auto val_findings = validate_stream_library(res.library, StreamFormat::Gdsii, 1);
    if (!val_findings.empty()) {
        res.findings = std::move(val_findings);
        res.ok = false;
        return res;
    }

    res.stats = compute_stream_stats(res.library);
    res.ok = true;
    return res;
}

}  // namespace kr::ic_stream
