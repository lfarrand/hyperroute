// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/antenna_intent.hpp"

#include "kr/input_sha256.hpp"
#include "kr/net_bounds.hpp"
#include "kr/swap_change_record.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
using Polarization = AntennaPolarization;
using Method = AntennaEvidenceKind;

void require(bool ok, std::string_view reason) {
    if (!ok) throw std::invalid_argument(std::string(reason));
}

void digest(std::string_view hash) {
    require(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == hash.npos,
            "Expected a lowercase SHA-256 digest");
}

constexpr auto names(AntennaKind) {
    return std::array{"Pcb", "ChipSmt", "CoaxLaunch", "StampedPifa", "Fpc", "Lds", "ExternalWire"};
}
constexpr auto names(Polarization) { return std::array{"Linear", "RHCP", "LHCP"}; }
constexpr auto names(AntennaGround) { return std::array{"Counterpoise", "GroundUnder", "GroundSlot"}; }
constexpr auto names(AntennaKeepout) { return std::array{"AllLayers", "SelectedLayers", "Drawing"}; }
constexpr auto names(AntennaState) {
    return std::array{"FreeSpace", "InEnclosure", "HandHeld", "Head", "HeadAndHand", "Mounted"};
}
constexpr auto names(Method) { return std::array{"Analytical", "VnaMeasured", "FullWaveEm", "OtaChamber"}; }

std::string head_hash(const std::vector<AntennaEvidence>& records) {
    return records.empty() ? input_sha256("antenna-ledger-v1") : records.back().record_sha256;
}

struct LedgerData {
    int schema_version = AntennaEvidenceLedger::schema_version;
    std::vector<AntennaEvidence> records;
    std::string head_sha256;
};

LedgerData snapshot(const AntennaEvidenceLedger& ledger) {
    return {ledger.schema_version, ledger.records(), head_hash(ledger.records())};
}

struct InstallationData {
    AntennaIntent intent;
    LedgerData ledger;
};

// Each field is declared once for strict reading, canonical writing and hashing.
template<class T>
void fields(T& v, auto field) {
    using Type = std::remove_const_t<T>;
    if constexpr (std::is_same_v<Type, AntennaIntent>) {
        field("schema_version", v.schema_version);
        field("id", v.id);
        field("kind", v.kind);
        field("radiator_id", v.radiator_id);
        field("footprint_id", v.footprint_id);
        field("document", v.document);
        field("revision", v.revision);
        field("model_min_hz", v.model_min_hz);
        field("model_max_hz", v.model_max_hz);
        field("feed", v.feed);
        field("return_path", v.return_path);
        field("reference_plane", v.reference_plane);
        field("impedance_ohm", v.impedance_ohm);
        field("matching_sites", v.matching_sites);
        field("ground", v.ground);
        field("keepout", v.keepout);
        field("allowed_um", v.allowed_um);
        field("board_sha256", v.board_sha256);
        field("stackup_sha256", v.stackup_sha256);
        field("feed_sha256", v.feed_sha256);
        field("bands", v.bands);
        field("hosts", v.hosts);
    } else if constexpr (std::is_same_v<Type, AntennaTerminal>) {
        field("ref", v.ref);
        field("pin", v.pin);
        field("net", v.net);
    } else if constexpr (std::is_same_v<Type, AntennaVolume>) {
        field("x_min", v.x_min);
        field("y_min", v.y_min);
        field("z_min", v.z_min);
        field("x_max", v.x_max);
        field("y_max", v.y_max);
        field("z_max", v.z_max);
    } else if constexpr (std::is_same_v<Type, AntennaBand>) {
        field("id", v.id);
        field("f_min_hz", v.f_min_hz);
        field("f_max_hz", v.f_max_hz);
        field("max_s11_db", v.max_s11_db);
        field("max_vswr", v.max_vswr);
        field("min_total_efficiency", v.min_total_efficiency);
        field("polarization", v.polarization);
        field("max_axial_ratio_db", v.max_axial_ratio_db);
        field("mimo_group", v.mimo_group);
        field("max_ecc", v.max_ecc);
    } else if constexpr (std::is_same_v<Type, AntennaHost>) {
        field("id", v.id);
        field("state", v.state);
        field("enclosure_sha256", v.enclosure_sha256);
        field("cable_sha256", v.cable_sha256);
    } else if constexpr (std::is_same_v<Type, AntennaObservation>) {
        field("s11_db", v.s11_db);
        field("vswr", v.vswr);
        field("total_efficiency", v.total_efficiency);
        field("polarization", v.polarization);
        field("axial_ratio_db", v.axial_ratio_db);
        field("ecc", v.ecc);
    } else if constexpr (std::is_same_v<Type, AntennaEvidence>) {
        field("band_id", v.band_id);
        field("host_id", v.host_id);
        field("kind", v.kind);
        field("observed", v.observed);
        field("configuration_sha256", v.configuration_sha256);
        field("artifact_sha256", v.artifact_sha256);
        field("record_sha256", v.record_sha256);
    } else if constexpr (std::is_same_v<Type, LedgerData>) {
        field("schema_version", v.schema_version);
        field("records", v.records);
        field("head_sha256", v.head_sha256);
    } else {
        static_assert(std::is_same_v<Type, InstallationData>);
        field("intent", v.intent);
        field("ledger", v.ledger);
    }
}

template<class T>
std::string encode(const T& v) {
    if constexpr (std::is_same_v<T, std::string>) {
        require(detail::valid_name(v), "Expected nonblank UTF-8 antenna text without controls");
        return quote_kicad_string(v);  // Only backslash and quote need escaping here.
    } else if constexpr (std::is_enum_v<T>) {
        const auto options = names(v);
        const auto n = static_cast<std::size_t>(v);
        require(n > 0 && n <= options.size(), "Unspecified or unknown antenna enum");
        return quote_kicad_string(options[n - 1]);
    } else if constexpr (std::is_integral_v<T>) {
        return std::to_string(v);
    } else if constexpr (std::is_same_v<T, double>) {
        require(std::isfinite(v), "Non-finite antenna quantity");
        char buf[64];
        const auto end = std::to_chars(buf, buf + sizeof buf, v == 0 ? 0 : v, std::chars_format::general);
        return {buf, end.ptr};
    } else if constexpr (requires { v.begin(); }) {
        std::string out = "[";
        for (const auto& x : v) {
            if (out.size() > 1) out += ',';
            out += encode(x);
        }
        return out + "]";
    } else {
        std::string out = "{";
        fields(v, [&](std::string_view key, const auto& x) {
            if constexpr (requires { x.has_value(); }) {
                if (!x) return;
            }
            if (out.size() > 1) out += ',';
            out += quote_kicad_string(key) + ":";
            if constexpr (requires { x.has_value(); }) out += encode(*x);
            else out += encode(x);
        });
        return out + "}";
    }
}

template<class T>
void decode(const Json& j, T& v) {
    if constexpr (std::is_same_v<T, std::string>) {
        require(j.kind == Kind::String, "Expected antenna text");
        v = j.str_val;
    } else if constexpr (std::is_enum_v<T>) {
        const auto options = names(v);
        const auto it = std::find(options.begin(), options.end(), j.str_val);
        require(it != options.end(), "Unknown antenna enum");
        v = static_cast<T>(it - options.begin() + 1);
    } else if constexpr (std::is_integral_v<T>) {
        require(j.is_int && std::in_range<T>(j.int_val), "Expected exact antenna integer");
        v = static_cast<T>(j.int_val);
    } else if constexpr (std::is_same_v<T, double>) {
        require(j.kind == Kind::Number, "Expected antenna quantity");
        v = j.num_val;
    } else if constexpr (requires { v.begin(); }) {
        require(j.kind == Kind::Array, "Expected antenna array");
        for (const auto& x : j.arr_val) decode(x, v.emplace_back());
    } else {
        require(j.kind == Kind::Object, "Expected antenna object");
        std::size_t found = 0;
        fields(v, [&](const char* key, auto& x) {
            const auto it = j.obj_val.find(key);
            if constexpr (requires { x.has_value(); }) {
                if (it == j.obj_val.end()) return;
                decode(it->second, x.emplace());
            } else {
                if (it == j.obj_val.end()) throw std::invalid_argument(std::string("Missing antenna field ") + key);
                decode(it->second, x);
            }
            ++found;
        });
        require(found == j.obj_val.size(), "Unknown antenna field");
    }
}

template<class T>
T parse(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    T result;
    decode(root, result);
    return result;
}

void validate_limits(std::optional<double> s11, std::optional<double> vswr,
                     std::optional<double> efficiency, std::optional<double> axial,
                     std::optional<double> ecc) {
    require(!s11 || *s11 <= 0, "S11 must be nonpositive in dB");
    require(!vswr || *vswr >= 1, "VSWR must be at least one");
    require(!efficiency || (*efficiency >= 0 && *efficiency <= 1), "Efficiency outside [0,1]");
    require(!axial || *axial >= 0, "Negative axial ratio in dB");
    require(!ecc || (*ecc >= 0 && *ecc <= 1), "ECC outside [0,1]");
}

void normalize(auto& items) {
    require(!items.empty(), "Antenna needs bands and installed states");
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    for (std::size_t i = 1; i < items.size(); ++i)
        require(items[i - 1].id != items[i].id, "Duplicate band or host id");
}

AntennaIntent checked(AntennaIntent a) {
    require(a.schema_version == 1, "Expected antenna schema version 1");
    require(a.feed.net != a.return_path.net &&
            (a.feed.ref != a.return_path.ref || a.feed.pin != a.return_path.pin), "Ambiguous RF return");
    require(a.impedance_ohm > 0, "Expected positive reference impedance");
    const auto& box = a.allowed_um;
    require(box.x_min < box.x_max && box.y_min < box.y_max && box.z_min < box.z_max,
            "Empty allowed volume");
    require(std::set<std::string>(a.matching_sites.begin(), a.matching_sites.end()).size() ==
            a.matching_sites.size(), "Duplicate matching site");
    digest(a.board_sha256);
    digest(a.stackup_sha256);
    digest(a.feed_sha256);
    normalize(a.bands);
    normalize(a.hosts);
    for (const auto& b : a.bands) {
        require(a.model_min_hz > 0 && a.model_min_hz <= b.f_min_hz && b.f_min_hz < b.f_max_hz &&
                b.f_max_hz <= a.model_max_hz, "Invalid band or outside model validity");
        require(b.max_s11_db || b.max_vswr, "Missing match limit");
        require(!b.max_ecc || b.mimo_group, "ECC requires a MIMO group");
        require(!b.max_axial_ratio_db || b.polarization != Polarization::Linear,
                "Axial ratio limit requires circular polarization");
        validate_limits(b.max_s11_db, b.max_vswr, b.min_total_efficiency, b.max_axial_ratio_db, b.max_ecc);
    }
    for (const auto& h : a.hosts) {
        digest(h.enclosure_sha256);
        require(a.kind != AntennaKind::CoaxLaunch || h.cable_sha256, "Missing coaxial cable");
        if (h.cable_sha256) digest(*h.cable_sha256);
    }
    // Also check text, enum values and finite numbers on direct C++ input.
    encode(a);
    return a;
}

const KiCadFootprint& footprint(const KiCadPcb& board, const std::string& ref) {
    const KiCadFootprint* found = nullptr;
    for (const auto& fp : board.footprints) {
        if (fp.reference != ref) continue;
        require(!found, "Ambiguous footprint reference");
        found = &fp;
    }
    require(found != nullptr, "Missing footprint");
    return *found;
}

void check_pin(const AntennaTerminal& t, const KiCadFootprint& fp,
               const SchematicNetlist& schematic, bool feed) {
    const auto it = schematic.pins.find({t.ref, t.pin});
    require(it != schematic.pins.end() && it->second.net == t.net, "Schematic terminal mismatch");
    const auto& role = it->second.pinfunction;
    require(feed ? (role == "RF" || role == "FEED" || role == "ANT")
                 : (role == "GND" || role == "RETURN" || role == "SHIELD"), "Unverified antenna pin role");
    const KiCadPad* pad = nullptr;
    for (const auto& p : fp.pads) {
        if (p.pad_number != t.pin) continue;
        require(!pad, "Ambiguous antenna pad");
        pad = &p;
    }
    require(!fp.dnp && pad && pad->net_name == t.net, "Unpopulated or mismatched antenna terminal");
}

// Include all shared inputs, but scope a result to exactly one band and pose.
// Missing targets are stale too, including after reload of a historical record.
std::string binding(const AntennaIntent& a, const std::string& band, const std::string& host) {
    const auto b = std::find_if(a.bands.begin(), a.bands.end(), [&](const auto& x) { return x.id == band; });
    const auto h = std::find_if(a.hosts.begin(), a.hosts.end(), [&](const auto& x) { return x.id == host; });
    if (b == a.bands.end() || h == a.hosts.end()) return {};
    auto scope = a;
    scope.bands = {*b};
    scope.hosts = {*h};
    return input_sha256(encode(scope));
}

std::string seal(AntennaEvidence record, const std::vector<AntennaEvidence>& prior) {
    const auto& o = record.observed;
    digest(record.configuration_sha256);
    digest(record.artifact_sha256);
    validate_limits(o.s11_db, o.vswr, o.total_efficiency, o.axial_ratio_db, o.ecc);
    const bool radiation = o.total_efficiency || o.polarization || o.axial_ratio_db || o.ecc;
    require(o.s11_db || o.vswr || radiation, "Empty evidence");
    require(record.kind != Method::VnaMeasured || !radiation, "Network data cannot establish radiation");
    // Link each record to its predecessor. This detects accidental edits and
    // reordering. Authentication of the source artifact belongs to the caller.
    record.record_sha256 = head_hash(prior);
    return input_sha256(encode(record));
}

bool covers(const AntennaBand& band, const std::vector<const AntennaObservation*>& measurements) {
    bool match_db = !band.max_s11_db, match_ratio = !band.max_vswr;
    bool efficiency = !band.min_total_efficiency, polarization = false;
    bool axial = !band.max_axial_ratio_db, ecc = !band.max_ecc;
    for (const auto* o : measurements) {
        if (o->s11_db && band.max_s11_db) {
            if (*o->s11_db > *band.max_s11_db) return false;
            match_db = true;
        }
        if (o->vswr && band.max_vswr) {
            if (*o->vswr > *band.max_vswr) return false;
            match_ratio = true;
        }
        if (o->total_efficiency && band.min_total_efficiency) {
            if (*o->total_efficiency < *band.min_total_efficiency) return false;
            efficiency = true;
        }
        if (o->polarization) {
            if (*o->polarization != band.polarization) return false;
            polarization = true;
        }
        if (o->axial_ratio_db && band.max_axial_ratio_db) {
            if (*o->axial_ratio_db > *band.max_axial_ratio_db) return false;
            axial = true;
        }
        if (o->ecc && band.max_ecc) {
            if (*o->ecc > *band.max_ecc) return false;
            ecc = true;
        }
    }
    return match_db && match_ratio && efficiency && polarization && axial && ecc;
}

}  // namespace

std::string antenna_board_sha256(std::string_view board) {
    const auto root = parse_kicad_sexpr(board);
    require(root.head() == "kicad_pcb", "Expected saved KiCad board");
    std::string physical;
    std::size_t start = 0;
    for (const auto* fp : root.find_all("footprint")) {
        for (const auto* p : fp->find_all("property")) {
            if (p->size() < 2 || p->items[1].atom != "HyperRoute.Antenna") continue;
            physical.append(board.substr(start, p->byte_start - start));
            start = p->byte_end;
        }
    }
    if (!start) return input_sha256(board);
    physical.append(board.substr(start));
    return input_sha256(physical);
}

std::string format_antenna_intent_json(const AntennaIntent& intent) {
    return encode(checked(intent));
}

AntennaIntent parse_antenna_intent_json(std::string_view json) {
    return checked(parse<AntennaIntent>(json));
}

AntennaIntent compile_antenna_prompt(const AntennaSelection& selection,
                                     const std::vector<AntennaIntent>& reviewed) {
    require(selection.rf_review_required, "Cannot suppress RF review");
    const AntennaIntent* result = nullptr;
    for (const auto& candidate : reviewed) {
        if (candidate.id != selection.id) continue;
        require(!result, "Ambiguous antenna selection");
        result = &candidate;
    }
    require(result != nullptr, "Unknown antenna selection");
    return checked(*result);
}

AntennaPreview::AntennaPreview(const AntennaIntent& current, const AntennaIntent& proposed,
                               const SchematicNetlist& schematic, const KiCadPcb& board)
    : before_(current), after_(checked(proposed)) {
    require(current.id == proposed.id, "Edit targets another antenna");
    require(proposed.board_sha256 == antenna_board_sha256(board.raw_text), "Antenna targets a different board");
    const auto& launch = footprint(board, proposed.feed.ref);
    require(launch.library_id == proposed.footprint_id, "Wrong antenna footprint");
    check_pin(proposed.feed, launch, schematic, true);
    check_pin(proposed.return_path, footprint(board, proposed.return_path.ref), schematic, false);
    for (const auto& ref : proposed.matching_sites) footprint(board, ref);
}

bool AntennaPreview::apply(AntennaIntent& current, bool rf_reviewed) const {
    if (!rf_reviewed || format_antenna_intent_json(current) != format_antenna_intent_json(before_)) return false;
    current = after_;
    return true;
}

bool AntennaPreview::undo(AntennaIntent& current) const {
    if (format_antenna_intent_json(current) != format_antenna_intent_json(after_)) return false;
    current = before_;
    return true;
}

void AntennaEvidenceLedger::append(const AntennaIntent& intent, std::string band_id, std::string host_id,
                                    Method kind, const AntennaObservation& observed, std::string_view artifact) {
    require(!artifact.empty(), "Missing evidence artifact");
    const auto configuration = binding(checked(intent), band_id, host_id);
    require(!configuration.empty(), "Unknown evidence band or host");
    AntennaEvidence record{std::move(band_id), std::move(host_id), kind, observed,
                           configuration, input_sha256(artifact), {}};
    record.record_sha256 = seal(record, records_);
    records_.push_back(std::move(record));
}

bool AntennaEvidenceLedger::stale(std::size_t index, const AntennaIntent& current) const {
    const auto& r = records_.at(index);
    return r.configuration_sha256 != binding(checked(current), r.band_id, r.host_id);
}

bool AntennaEvidenceLedger::certified(const AntennaIntent& current) const {
    const auto a = checked(current);
    std::map<std::pair<std::string, std::string>, std::vector<const AntennaObservation*>> measured;
    for (const auto& r : records_) {
        if (r.kind != Method::VnaMeasured && r.kind != Method::OtaChamber) continue;
        if (r.configuration_sha256 == binding(a, r.band_id, r.host_id))
            measured[{r.band_id, r.host_id}].push_back(&r.observed);
    }
    for (const auto& b : a.bands) {
        for (const auto& h : a.hosts) {
            const auto it = measured.find({b.id, h.id});
            if (it == measured.end() || !covers(b, it->second)) return false;
        }
    }
    return true;
}

std::string AntennaEvidenceLedger::json() const {
    return encode(snapshot(*this));
}

AntennaEvidenceLedger AntennaEvidenceLedger::from_json(std::string_view json) {
    auto data = parse<LedgerData>(json);
    return restore(data.schema_version, std::move(data.records), data.head_sha256);
}

AntennaEvidenceLedger AntennaEvidenceLedger::restore(int version, std::vector<AntennaEvidence> records,
                                                       const std::string& head) {
    require(version == schema_version, "Expected antenna ledger version 1");
    require(head == head_hash(records), "Antenna evidence head mismatch");
    AntennaEvidenceLedger result;
    for (auto& r : records) {
        require(r.record_sha256 == seal(r, result.records_), "Broken antenna evidence chain");
        result.records_.push_back(std::move(r));
    }
    return result;
}

std::string format_antenna_property(const AntennaInstallation& installation, bool schematic) {
    const auto value = encode(InstallationData{checked(installation.intent), snapshot(installation.ledger)});
    return "(property \"HyperRoute.Antenna\" " + quote_kicad_string(value) +
           (schematic ? " (at 0 0 0) (hide yes) (effects (font (size 1.27 1.27))))"
                      : " (at 0 0) (layer \"F.Fab\") (hide yes))");
}

AntennaInstallation read_antenna_property(const KiCadSExpr& owner) {
    require(owner.head() == "symbol" || owner.head() == "footprint", "Expected a symbol or footprint");
    const KiCadSExpr* property = nullptr;
    const KiCadSExpr* reference = nullptr;
    for (const auto* p : owner.find_all("property")) {
        if (p->size() < 2) continue;
        if (p->items[1].atom == "Reference") {
            require(!reference && p->size() >= 3, "Ambiguous or malformed antenna reference");
            reference = p;
        }
        if (p->items[1].atom != "HyperRoute.Antenna") continue;
        require(!property && p->size() >= 3 && p->items[2].quoted, "Ambiguous or malformed antenna property");
        property = p;
    }
    require(property != nullptr, "Missing antenna property");
    auto data = parse<InstallationData>(property->items[2].atom);
    require(reference && reference->items[2].atom == data.intent.feed.ref, "Antenna property on wrong part");
    if (owner.head() == "footprint")
        require(owner.items[1].atom == data.intent.footprint_id, "Antenna property on wrong footprint");
    auto& ledger = data.ledger;
    auto restored = AntennaEvidenceLedger::restore(ledger.schema_version, std::move(ledger.records),
                                                    ledger.head_sha256);
    return {checked(std::move(data.intent)), std::move(restored)};
}

}  // namespace kr
