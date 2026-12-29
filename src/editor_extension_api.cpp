// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/editor_extension_api.hpp"
#include "kr/input_sha256.hpp"
#include "kr/placement_io.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <type_traits>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <userenv.h>
#include <atomic>
#include <future>
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#endif

namespace kr {
namespace {

using Cap = ExtensionCapability;
using Json = detail::JsonValue;
using Grants = std::set<Cap>;
constexpr int extent = 2'000'000;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

bool identifier(std::string_view s) {
    return !s.empty() && s.size() <= 128 &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-+") == s.npos;
}

const char* name(Cap cap) {
    switch (cap) {
        case Cap::READ_SELECTION: return "READ_SELECTION";
        case Cap::READ_NETLIST: return "READ_NETLIST";
        case Cap::READ_BOARD_GEOMETRY: return "READ_BOARD_GEOMETRY";
        case Cap::PROPOSE_SILKSCREEN_EDIT: return "PROPOSE_SILKSCREEN_EDIT";
        case Cap::PROPOSE_COPPER_EDIT: return "PROPOSE_COPPER_EDIT";
        case Cap::PROPOSE_COMPONENT_MOVE: return "PROPOSE_COMPONENT_MOVE";
        case Cap::PROPOSE_PROPERTY_EDIT: return "PROPOSE_PROPERTY_EDIT";
    }
    throw std::runtime_error("Unknown capability");
}

// Protocol 1 uses printable ASCII identifiers and values. Never interpolate
// untrusted bytes as JSON syntax, even when they came from the board.
std::string quoted_text(std::string_view s) {
    check(s.size() <= 256, "Field too long");
    std::string out = "\"";
    for (char c : s) {
        check(c >= ' ' && c <= '~', "Unsupported field character");
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::string snapshot(const KiCadPcb& pcb, const std::string& hash, const Grants& grants,
                     const EditorExtensionHost::Selection& selection, const ExtensionPolicy& p) {
    std::string out = "{\"schema_version\":1,\"baseline_sha256\":\"" + hash + "\"";
    auto append = [&](const std::string& bytes) {
        check(out.size() + bytes.size() <= p.max_payload_bytes, "Snapshot too large");
        out += bytes;
    };
    auto array = [&](const char* key, const auto& values, auto encode) {
        append(",\"" + std::string(key) + "\":[");
        bool first = true;
        for (const auto& value : values) {
            if (!first) append(",");
            first = false;
            append(encode(value));
        }
        append("]");
    };
    if (grants.contains(Cap::READ_SELECTION))
        array("selection", selection, quoted_text);
    if (grants.contains(Cap::READ_NETLIST)) {
        array("nets", pcb.nets, [](const auto& net) { return quoted_text(net.name); });
        append(",\"pins\":[");
        bool first = true;
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (!first) append(",");
                first = false;
                append("[" + quoted_text(fp.reference) + "," + quoted_text(pad.pad_number) + "," +
                       quoted_text(pad.net_name) + "]");
            }
        }
        append("]");
    }
    if (grants.contains(Cap::READ_BOARD_GEOMETRY)) {
        auto number = [](double value) {
            check(std::isfinite(value) && std::abs(value) <= extent, "Invalid board geometry");
            return std::to_string(std::llround(value));
        };
        auto xy = [&](Vec2 v) { return number(v.x) + "," + number(v.y); };
        append(",\"bounds_um\":[" + std::to_string(p.left_um) + "," + std::to_string(p.top_um) +
               "," + std::to_string(p.right_um) + "," + std::to_string(p.bottom_um) + "]");
        array("parts", pcb.footprints, [&](const auto& fp) {
            return "[" + quoted_text(fp.reference) + "," + xy(fp.position_um) + "," +
                   number(fp.rotation_deg) + "]";
        });
        array("tracks", pcb.segments, [&](const auto& seg) {
            return "[" + quoted_text(seg.uuid) + "," + xy(seg.start_um) + "," + xy(seg.end_um) +
                   "," + number(seg.width_um) + "]";
        });
        array("vias", pcb.vias, [&](const auto& via) {
            return "[" + xy(via.position_um) + "," + number(via.size_um) + "]";
        });
    }
    append("}");
    return out;
}

void fields(const Json& obj, std::initializer_list<const char*> keys) {
    check(obj.kind == Json::Kind::Object && obj.obj_val.size() == keys.size(), "Unexpected proposal fields");
    for (auto key : keys) check(obj.obj_val.contains(key), "Missing proposal field");
}

const std::string& string_value(const Json& value) {
    check(value.kind == Json::Kind::String && !value.str_val.empty(), "Expected a nonempty string");
    quoted_text(value.str_val);
    return value.str_val;
}

int integer(const Json& obj, const char* key) {
    const auto& v = obj.obj_val.at(key);
    check(v.is_int && v.int_val >= -extent && v.int_val <= extent, "Expected bounded integer");
    return static_cast<int>(v.int_val);
}

EditorOperation decode(const Json& obj, const Grants& grants, std::size_t& steps) {
    auto str = [&](const char* key) { return string_value(obj.obj_val.at(key)); };
    auto num = [&](const char* key) { return integer(obj, key); };
    auto allow = [&](Cap cap) {
        check(grants.contains(cap), "Operation not granted");
        check(steps > 0, "Step limit exceeded");
        --steps;
    };
    const auto op = str("op");
    if (op == "MovePart") {
        allow(Cap::PROPOSE_COMPONENT_MOVE);
        fields(obj, {"op", "ref", "x_um", "y_um"});
        return MovePart{str("ref"), num("x_um"), num("y_um")};
    }
    if (op == "RotatePart") {
        allow(Cap::PROPOSE_COMPONENT_MOVE);
        fields(obj, {"op", "ref", "angle_deg"});
        return RotatePart{str("ref"), num("angle_deg")};
    }
    if (op == "MoveRefdesText") {
        allow(Cap::PROPOSE_SILKSCREEN_EDIT);
        fields(obj, {"op", "ref", "local_x_um", "local_y_um"});
        return MoveRefdesText{str("ref"), num("local_x_um"), num("local_y_um")};
    }
    if (op == "AddVia") {
        allow(Cap::PROPOSE_COPPER_EDIT);
        fields(obj, {"op", "net", "x_um", "y_um", "diameter_um", "drill_um"});
        return AddVia{str("net"), num("x_um"), num("y_um"), num("diameter_um"), num("drill_um")};
    }
    if (op == "ResizeTrack") {
        allow(Cap::PROPOSE_COPPER_EDIT);
        fields(obj, {"op", "uuid", "width_um"});
        return ResizeTrack{str("uuid"), num("width_um")};
    }
    if (op == "SetComponentProperty") {
        allow(Cap::PROPOSE_PROPERTY_EDIT);
        fields(obj, {"op", "ref", "key", "value"});
        return SetComponentProperty{str("ref"), str("key"), str("value")};
    }
    if (op == "AlignPartsGrid") {
        allow(Cap::PROPOSE_COMPONENT_MOVE);
        fields(obj, {"op", "refs", "grid_um"});
        const auto& refs = obj.obj_val.at("refs");
        check(refs.kind == Json::Kind::Array && !refs.arr_val.empty() && refs.arr_val.size() <= steps,
              "Invalid grid selection or step limit exceeded");
        steps -= refs.arr_val.size();
        AlignPartsGrid grid{{}, num("grid_um")};
        for (const auto& ref : refs.arr_val) grid.refs.push_back(string_value(ref));
        return grid;
    }
    throw std::runtime_error("Unknown operation");
}

UndoableActionProposal parse(std::string_view response, const std::string& hash,
                             const ExtensionPolicy& policy, const Grants& grants) {
    check(response.size() <= policy.max_payload_bytes, "Proposal too large");
    Json root;
    std::string error;
    check(detail::StrictJsonParser(response).parse(root, error), "Malformed proposal");
    fields(root, {"schema_version", "baseline_sha256", "operations"});
    check(integer(root, "schema_version") == 1, "Unknown proposal schema");
    check(string_value(root.obj_val.at("baseline_sha256")) == hash, "Stale proposal");
    const auto& ops = root.obj_val.at("operations");
    check(ops.kind == Json::Kind::Array && !ops.arr_val.empty() && ops.arr_val.size() <= policy.max_operations,
          "Invalid operation count");
    UndoableActionProposal proposal{hash, {}};
    auto steps = policy.max_steps;
    for (const auto& op : ops.arr_val) proposal.operations.push_back(decode(op, grants, steps));
    return proposal;
}

std::string mm(int um) {
    const auto n = std::abs(um);
    return (um < 0 ? "-" : "") + std::to_string(n / 1000) + "." + std::to_string(1000 + n % 1000).substr(1);
}

const KiCadSExpr& child(const KiCadSExpr& parent, const char* key, std::size_t min_size) {
    const auto nodes = parent.find_all(key);
    check(nodes.size() == 1 && nodes.front()->size() >= min_size, "Missing or ambiguous board field");
    return *nodes.front();
}

const KiCadSExpr& property(const KiCadSExpr& node, std::string_view key) {
    const KiCadSExpr* match = nullptr;
    for (const auto& item : node.items) {
        if (!item.is_list || item.size() < 3) continue;
        if ((item.head() == "property" && item.atom_at(1) == key) ||
            (key == "Reference" && item.head() == "fp_text" && item.atom_at(1) == "reference")) {
            check(!match, "Ambiguous field");
            match = &item;
        }
    }
    check(match && !match->items[2].is_list, "Missing field");
    for (const auto& token : match->items) {
        if (token.is_list && token.head() == "locked")
            check(token.size() == 2 && token.atom_at(1) == "no", "Locked field");
        check(token.is_list || token.quoted || token.atom != "locked", "Locked field");
    }
    return *match;
}

// Resolve against one immutable parse. Collect atom replacements by original
// offset. Only the native writer can supply the text of a complete record.
class Batch {
public:
    Batch(const KiCadPcb& pcb, const ExtensionPolicy& policy) : pcb_(pcb), policy_(policy) {
        for (const auto& fp : pcb.footprints)
            if (!parts_.emplace(fp.reference, &fp).second) parts_[fp.reference] = nullptr;
        for (const auto& track : pcb.segments)
            if (!tracks_.emplace(track.uuid, &track).second) tracks_[track.uuid] = nullptr;
    }

    KiCadEditSet build(const UndoableActionProposal& proposal) {
        for (const auto& op : proposal.operations)
            std::visit([&](const auto& action) { add(action); }, op);
        for (const auto& [index, atoms] : changes_) {
            const auto& node = pcb_.root.items.at(index);
            auto raw = pcb_.raw_text.substr(node.byte_start, node.byte_end - node.byte_start);
            for (const auto& [offset, patch] : atoms)
                raw.replace(offset - node.byte_start, patch.size, patch.value);
            edits_.replace_top_level_raw.emplace_back(index, std::move(raw));
        }
        if (!moves_.empty()) {
            std::vector<PlacementMove> moves;
            for (const auto& [ref, move] : moves_) moves.push_back(move);
            auto result = apply_placement_moves_to_pcb_text(pcb_.write_with_edits(edits_), moves);
            check(result.ok, "Placement rejected");
            const auto changed = read_kicad_pcb(result.pcb_text, UnknownBoardToken::Preserve);
            for (const auto& [ref, move] : moves_) {
                const auto index = parts_.at(ref)->top_level_index;
                const auto& node = changed.root.items.at(index);
                std::erase_if(edits_.replace_top_level_raw, [&](const auto& edit) { return edit.first == index; });
                edits_.replace_top_level_raw.emplace_back(index,
                    changed.raw_text.substr(node.byte_start, node.byte_end - node.byte_start));
            }
        }
        return std::move(edits_);
    }

    void validate(const KiCadPcb& after) const {
        for (const auto& fp : after.footprints) {
            if (moves_.contains(fp.reference)) {
                inside(fp.position_um);
                for (const auto& pad : fp.pads) {
                    const auto box = pad.copper_shape_world().bbox();
                    inside({box.x0, box.y0});
                    inside({box.x1, box.y1});
                }
            }
            if (labels_.contains(fp.reference)) {
                const auto& label = property(after.root.items.at(fp.top_level_index), "Reference");
                const auto& at = child(label, "at", 3);
                const double x = at.number_at(1) * 1000, y = at.number_at(2) * 1000;
                inside(fp.position_um + rotate({x, y}, -fp.rotation_deg));
            }
        }
    }

private:
    struct Patch { std::size_t size; std::string value; };
    const KiCadPcb& pcb_;
    const ExtensionPolicy& policy_;
    KiCadEditSet edits_;
    std::map<std::string, const KiCadFootprint*> parts_;
    std::map<std::string, const KiCadSegment*> tracks_;
    std::map<std::string, PlacementMove> moves_;
    std::set<std::string> labels_, translated_, rotated_;
    std::map<std::size_t, std::map<std::size_t, Patch, std::greater<>>> changes_;

    void inside(Vec2 pt, double radius = 0) const {
        check(pt.x - radius >= policy_.left_um && pt.x + radius <= policy_.right_um &&
              pt.y - radius >= policy_.top_um && pt.y + radius <= policy_.bottom_um, "Outside board bounds");
    }

    void patch(std::size_t index, const KiCadSExpr& atom, std::string value) {
        check(!atom.is_list && changes_[index].emplace(atom.byte_start,
              Patch{atom.byte_end - atom.byte_start, std::move(value)}).second, "Conflicting field edit");
    }

    const KiCadFootprint& part(const std::string& ref) const {
        const auto it = parts_.find(ref);
        check(it != parts_.end() && it->second && !it->second->locked, "Unknown, ambiguous or locked part");
        return *it->second;
    }

    PlacementMove& pose(const std::string& ref) {
        const auto& fp = part(ref);
        for (const auto& pad : fp.pads)
            check(!pad.locked && !policy_.locked_nets.contains(pad.net_name), "Locked pad or net");
        check(fp.layer == "F.Cu" || fp.layer == "B.Cu", "Unsupported component layer");
        child(pcb_.root.items.at(fp.top_level_index), "at", 3);
        return moves_.try_emplace(ref, PlacementMove{ref, fp.uuid, fp.position_um.x, fp.position_um.y,
            fp.rotation_deg, fp.layer == "B.Cu" ? PlacementSide::Back : PlacementSide::Front}).first->second;
    }

    void move(const std::string& ref, double x, double y) {
        check(translated_.insert(ref).second, "Duplicate move");
        inside({x, y});
        auto& m = pose(ref);
        m.new_x_um = x;
        m.new_y_um = y;
    }

    void add(const MovePart& op) { move(op.ref, op.x_um, op.y_um); }

    void add(const RotatePart& op) {
        check(op.angle_deg >= -360 && op.angle_deg <= 360 && rotated_.insert(op.ref).second,
              "Invalid or duplicate rotation");
        pose(op.ref).new_angle_deg = op.angle_deg;
    }

    void add(const AlignPartsGrid& op) {
        check(op.grid_um > 0, "Invalid grid spacing");
        auto snap = [&](double v) { return std::round(v / op.grid_um) * op.grid_um; };
        for (const auto& ref : op.refs) {
            const auto pt = part(ref).position_um;
            move(ref, snap(pt.x), snap(pt.y));
        }
    }

    void add(const MoveRefdesText& op) {
        const auto index = part(op.ref).top_level_index;
        const auto& field = property(pcb_.root.items.at(index), "Reference");
        const auto& layer = child(field, "layer", 2).atom_at(1);
        check(layer == "F.SilkS" || layer == "B.SilkS", "Reference is not on silkscreen");
        const auto& at = child(field, "at", 3);
        patch(index, at.items[1], mm(op.local_x_um));
        patch(index, at.items[2], mm(op.local_y_um));
        labels_.insert(op.ref);
    }

    void add(const SetComponentProperty& op) {
        check(op.key == "Value" || op.key == "MPN" || op.key == "Description" || op.key == "Comment",
              "Property not permitted");
        check(op.value.find('$') == std::string::npos, "Variable expansion not permitted");
        const auto index = part(op.ref).top_level_index;
        const auto& field = property(pcb_.root.items.at(index), op.key);
        patch(index, field.items[2], quote_kicad_string(op.value));
    }

    void add(const ResizeTrack& op) {
        const auto it = tracks_.find(op.uuid);
        check(it != tracks_.end() && it->second && op.width_um > 0, "Invalid track or width");
        const auto& seg = *it->second;
        check(!seg.locked && !policy_.locked_nets.contains(seg.net_name), "Locked track or net");
        inside(seg.start_um, op.width_um / 2.0);
        inside(seg.end_um, op.width_um / 2.0);
        const auto index = seg.top_level_index;
        patch(index, child(pcb_.root.items.at(index), "width", 2).items[1], mm(op.width_um));
    }

    void add(const AddVia& op) {
        const auto* net = pcb_.find_net(op.net);
        check(net && !policy_.locked_nets.contains(op.net), "Unknown or locked net");
        check(op.drill_um > 0 && op.diameter_um > op.drill_um, "Invalid via dimensions");
        check(pcb_.find_layer("F.Cu") && pcb_.find_layer("B.Cu"), "Missing via layers");
        KiCadVia via;
        via.position_um = {double(op.x_um), double(op.y_um)};
        via.size_um = op.diameter_um;
        via.drill_um = op.drill_um;
        inside(via.position_um, via.size_um / 2);
        via.start_layer = "F.Cu";
        via.end_layer = "B.Cu";
        via.net_name = op.net;
        via.net_id = net->id;
        edits_.add_vias.push_back(std::move(via));
    }
};

#ifdef _WIN32
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    void close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

void win_check(BOOL ok) {
    if (!ok) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Extension sandbox");
}

// A new SID on each invocation prevents a helper from recovering an earlier
// selection or netlist after a grant is withdrawn. Never adopt an existing SID.
struct Invocation {
    std::wstring profile;
    SECURITY_CAPABILITIES sandbox{};

    Invocation() {
        static std::atomic<unsigned> sequence{};
        profile = L"HR.Action." + std::to_wstring(GetCurrentProcessId()) + L"." +
                  std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(++sequence);
        const auto hr = CreateAppContainerProfile(profile.c_str(), profile.c_str(), profile.c_str(),
                                                   nullptr, 0, &sandbox.AppContainerSid);
        check(SUCCEEDED(hr), "Cannot isolate extension");
    }
    ~Invocation() {
        FreeSid(sandbox.AppContainerSid);
        DeleteAppContainerProfile(profile.c_str());
    }
    Invocation(const Invocation&) = delete;
    Invocation& operator=(const Invocation&) = delete;
};

std::string run_helper(const std::filesystem::path& path, const std::string& hash,
                       std::string_view request, const ExtensionPolicy& policy) {
    namespace fs = std::filesystem;
    check(path.is_absolute() && path.root_name().native().size() == 2 &&
          path.native().find(L'\0') == std::wstring::npos && path.extension() == L".exe" &&
          GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED && path == fs::canonical(path),
          "Expected a local canonical executable");
    // Deny replacement or writes until the child exits. Hash the open handle.
    Handle image;
    image.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    win_check(image.value != INVALID_HANDLE_VALUE);
    BY_HANDLE_FILE_INFORMATION info{};
    win_check(GetFileInformationByHandle(image.value, &info));
    check(!(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && info.nNumberOfLinks == 1 &&
          !info.nFileSizeHigh && info.nFileSizeLow && info.nFileSizeLow <= 64 * 1024 * 1024, "Invalid executable");
    std::string bytes(info.nFileSizeLow, '\0');
    DWORD count = 0;
    win_check(ReadFile(image.value, bytes.data(), info.nFileSizeLow, &count, nullptr));
    check(count == bytes.size() && input_sha256(bytes) == hash, "Entrypoint digest mismatch");

    Invocation invocation;
    Handle input, writer, reader, output, job, process, thread;
    win_check(CreatePipe(&input.value, &writer.value, nullptr, 0));
    win_check(CreatePipe(&reader.value, &output.value, nullptr, 0));
    HANDLE inherit[]{input.value, output.value};
    for (auto h : inherit) win_check(SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT));
    job.value = CreateJobObjectW(nullptr, nullptr);
    win_check(job.value != nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = 256 * 1024 * 1024;
    win_check(SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)));

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
    std::vector<unsigned char> storage(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    win_check(InitializeProcThreadAttributeList(list, 3, 0, &size));
    std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)>
        guard(list, DeleteProcThreadAttributeList);
    win_check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                         inherit, sizeof(inherit), nullptr, nullptr));
    win_check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                         &job.value, sizeof(job.value), nullptr, nullptr));
    win_check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                         &invocation.sandbox, sizeof(invocation.sandbox), nullptr, nullptr));
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = input.value;
    start.StartupInfo.hStdOutput = output.value;
    start.lpAttributeList = list;
    std::wstring root(MAX_PATH, L'\0');
    const auto len = GetWindowsDirectoryW(root.data(), MAX_PATH);
    check(len && len < root.size(), "Missing Windows directory");
    root.resize(len);
    std::wstring env = L"LOCALAPPDATA=" + root + L'\0' + L"SystemRoot=" + root + L'\0';
    PROCESS_INFORMATION pi{};
    wchar_t command[] = L"editor-action";
    const auto deadline = std::chrono::steady_clock::now() + policy.timeout;
    win_check(CreateProcessW(path.c_str(), command, nullptr, nullptr, TRUE,
                             EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                             env.data(), root.c_str(), &start.StartupInfo, &pi));
    thread.value = pi.hThread;
    process.value = pi.hProcess;
    input.close();
    output.close();

    // Cover blocked writes, reads and a helper that closes stdout but never exits.
    // Killing the job closes both child pipe ends before the future is joined.
    auto exchange = std::async(std::launch::async, [&] {
        DWORD n = 0;
        win_check(WriteFile(writer.value, request.data(), static_cast<DWORD>(request.size()), &n, nullptr));
        check(n == request.size(), "Short snapshot write");
        writer.close();
        char buffer[4096];
        std::string reply;
        while (ReadFile(reader.value, buffer, sizeof(buffer), &n, nullptr)) {
            check(n && reply.size() + n <= policy.max_payload_bytes, "Extension output limit exceeded");
            reply.append(buffer, n);
        }
        check(GetLastError() == ERROR_BROKEN_PIPE, "Extension pipe failure");
        win_check(WaitForSingleObject(process.value, INFINITE) == WAIT_OBJECT_0);
        DWORD status = 0;
        win_check(GetExitCodeProcess(process.value, &status));
        check(status == 0, "Extension exited unsuccessfully");
        return reply;
    });
    if (exchange.wait_until(deadline) != std::future_status::ready) {
        job.close();
        throw std::runtime_error("Extension timed out");
    }
    return exchange.get();
}
#elif defined(__APPLE__) || defined(__linux__)
struct Descriptor {
    int fd = -1;
    explicit Descriptor(int value = -1) : fd(value) {}
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor() { close(); }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
};

bool retry_io() { return errno == EINTR || errno == EAGAIN; }

struct Pipe {
    Descriptor reader, writer;

    explicit Pipe(bool to_child) {
        int ends[2];
#ifdef __linux__
        check(pipe2(ends, O_CLOEXEC) == 0, "Cannot open extension pipe");
#else
        check(pipe(ends) == 0, "Cannot open extension pipe");
#endif
        reader.fd = ends[0];
        writer.fd = ends[1];
        // Keep all sources distinct from dup2 targets even in a GUI without stdio.
        for (int* fd : {&reader.fd, &writer.fd}) {
            if (*fd < 3) {
                const int copy = fcntl(*fd, F_DUPFD_CLOEXEC, 3);
                check(copy >= 0, "Cannot move extension pipe");
                ::close(*fd);
                *fd = copy;
            }
#ifndef __linux__
            check(fcntl(*fd, F_SETFD, FD_CLOEXEC) == 0, "Cannot isolate extension pipe");
#endif
        }
        check(fcntl(to_child ? writer.fd : reader.fd, F_SETFL, O_NONBLOCK) == 0,
              "Cannot configure extension pipe");
    }
};

// Execute only the bytes we hashed, even if the original is replaced during launch.
std::string verified_image(const std::filesystem::path& path, const std::string& hash) {
    check(path.is_absolute() && path.native().find('\0') == std::string::npos &&
          path.native() == std::filesystem::canonical(path).native(), "Expected a local canonical executable");
    Descriptor file(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat st{};
    check(file.fd >= 0 && fstat(file.fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
          (st.st_uid == geteuid() || st.st_uid == 0) && !(st.st_mode & (S_IWGRP | S_IWOTH | S_ISUID | S_ISGID)) &&
          access(path.c_str(), X_OK) == 0 && st.st_size > 0 && st.st_size <= 64 * 1024 * 1024,
          "Invalid executable");
    std::string bytes(static_cast<std::size_t>(st.st_size), '\0');
    for (std::size_t pos = 0; pos < bytes.size();) {
        const auto n = read(file.fd, bytes.data() + pos, bytes.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        check(n > 0, "Cannot read extension");
        pos += static_cast<std::size_t>(n);
    }
    check(input_sha256(bytes) == hash, "Entrypoint digest mismatch");
    return bytes;
}

struct Workspace {
    std::string directory, image;
    Workspace() {
        directory = (std::filesystem::canonical("/tmp") / "kr-action-XXXXXX").string();
        check(mkdtemp(directory.data()) != nullptr, "Cannot create extension directory");
    }
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    ~Workspace() {
        if (!image.empty()) unlink(image.c_str());
        rmdir(directory.c_str());
    }
    void install(std::string_view bytes) {
        image = directory + "/action";
        Descriptor file(open(image.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0500));
        check(file.fd >= 0, "Cannot stage extension");
        while (!bytes.empty()) {
            const auto n = write(file.fd, bytes.data(), bytes.size());
            if (n < 0 && errno == EINTR) continue;
            check(n > 0, "Cannot write extension");
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
    }
};

#ifdef __linux__
// Landlock ABI 3 includes truncation. Restrict reads and execution to the
// private image, system libraries and the system shell for #!/bin/sh actions.
struct Sandbox {
    Descriptor rules;
    explicit Sandbox(const Workspace& work) {
        landlock_ruleset_attr attr{};
        // Bits 0 through 14 are fixed by ABI 3, including TRUNCATE even
        // when the build machine's headers predate that name.
        attr.handled_access_fs = (1ULL << 15) - 1;
        Descriptor created(static_cast<int>(syscall(SYS_landlock_create_ruleset, &attr, sizeof(attr), 0)));
        rules.fd = fcntl(created.fd, F_DUPFD_CLOEXEC, 3);
        check(rules.fd >= 0, "Extension requires Landlock ABI 3");
        for (const char* path : {work.image.c_str(), "/bin/sh", "/lib", "/lib64", "/usr/lib", "/usr/lib64"}) {
            Descriptor file(open(path, O_PATH | O_CLOEXEC));
            if (file.fd < 0 && errno == ENOENT) continue;
            landlock_path_beneath_attr rule{};
            rule.parent_fd = file.fd;
            rule.allowed_access = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_READ_FILE;
            check(file.fd >= 0 && syscall(SYS_landlock_add_rule, rules.fd, LANDLOCK_RULE_PATH_BENEATH,
                                          &rule, 0) == 0, "Cannot restrict extension files");
        }
    }
    bool confine() const {
#if defined(__x86_64__)
        constexpr auto arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
        constexpr auto arch = AUDIT_ARCH_AARCH64;
#else
        constexpr auto arch = 0U;
#endif
        // Permit the dynamic loader and single-process stdio. No sockets,
        // process creation, signals to other processes or changes of group.
#define KR_ALLOW(n) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##n, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
        sock_filter calls[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
            KR_ALLOW(execve), KR_ALLOW(exit), KR_ALLOW(exit_group), KR_ALLOW(read), KR_ALLOW(write),
            KR_ALLOW(readv), KR_ALLOW(writev), KR_ALLOW(pread64), KR_ALLOW(close), KR_ALLOW(openat),
            KR_ALLOW(newfstatat), KR_ALLOW(fstat), KR_ALLOW(statx), KR_ALLOW(lseek), KR_ALLOW(fcntl),
            KR_ALLOW(dup), KR_ALLOW(dup3), KR_ALLOW(getcwd), KR_ALLOW(readlinkat), KR_ALLOW(faccessat),
#ifdef __x86_64__
            KR_ALLOW(arch_prctl), KR_ALLOW(access), KR_ALLOW(readlink), KR_ALLOW(dup2),
            KR_ALLOW(stat), KR_ALLOW(lstat), KR_ALLOW(getpgrp),
#endif
            KR_ALLOW(brk), KR_ALLOW(mmap), KR_ALLOW(munmap), KR_ALLOW(mremap), KR_ALLOW(mprotect),
            KR_ALLOW(madvise), KR_ALLOW(futex), KR_ALLOW(set_tid_address), KR_ALLOW(set_robust_list),
            KR_ALLOW(rseq), KR_ALLOW(rt_sigaction), KR_ALLOW(rt_sigprocmask), KR_ALLOW(rt_sigreturn),
            KR_ALLOW(sigaltstack), KR_ALLOW(getuid), KR_ALLOW(geteuid), KR_ALLOW(getgid), KR_ALLOW(getegid),
            KR_ALLOW(getpid), KR_ALLOW(getppid), KR_ALLOW(gettid), KR_ALLOW(getpgid), KR_ALLOW(getrandom),
            KR_ALLOW(clock_gettime), KR_ALLOW(clock_nanosleep), KR_ALLOW(nanosleep), KR_ALLOW(uname),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)};
#undef KR_ALLOW
        sock_fprog filter{static_cast<unsigned short>(std::size(calls)), calls};
        return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
               syscall(SYS_landlock_restrict_self, rules.fd, 0) == 0 &&
               syscall(SYS_close_range, 3U, ~0U, 0U) == 0 &&
               prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
    }
};
#endif

bool bound(int resource, rlim_t value) {
    const rlimit limit{value, value};
    return setrlimit(resource, &limit) == 0;
}

struct Child {
    pid_t pid;
    explicit Child(pid_t value) : pid(value) {}
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child() {
        if (pid <= 0) return;
        // The leader is still ours. Cover the race before setpgid as well.
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
        int status{};
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    bool finished() {
        int status{};
        const auto rc = waitpid(pid, &status, WNOHANG);
        if (!rc || (rc < 0 && errno == EINTR)) return false;
        pid = -1;
        check(rc > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0, "Extension exited unsuccessfully");
        return true;
    }
};

std::string run_helper(const std::filesystem::path& path, const std::string& hash,
                       std::string_view request, const ExtensionPolicy& policy) {
    Workspace work;
    work.install(verified_image(path, hash));
    Pipe input(true), output(false), errors(false);
    std::string pwd = "PWD=" + work.directory;
    char locale[] = "LC_ALL=C", search[] = "PATH=/usr/bin:/bin";
    char* env[]{locale, search, pwd.data(), nullptr};
#ifdef __APPLE__
    const int max_fd = getdtablesize();
    check(max_fd > 0, "Cannot isolate extension descriptors");
    std::string image = "ACTION=" + work.image, directory = "DIR=" + work.directory;
    char launcher[] = "/usr/bin/sandbox-exec", define[] = "-D", profile[] = "-p";
    char rules[] = R"((version 1)(deny default)(allow sysctl-read)
        (allow process-exec file-read* file-map-executable
            (literal (param "ACTION")) (literal "/bin/sh") (literal "/bin/bash") (literal "/bin/dash"))
        (allow file-read* file-map-executable (subpath "/usr/lib") (subpath "/System/Library")
            (literal "/private/var/select/sh"))
        (allow file-read* (literal "/") (literal (param "DIR"))))";
    char* args[]{launcher, define, image.data(), define, directory.data(), profile, rules, work.image.data(), nullptr};
#else
    Sandbox sandbox(work);
    char* args[]{work.image.data(), nullptr};
#endif
    using Clock = std::chrono::steady_clock;
    const auto cpu = static_cast<rlim_t>((policy.timeout.count() + 999) / 1000 + 1);
    const auto deadline = Clock::now() + policy.timeout;
    const auto pid = fork();
    check(pid >= 0, "Cannot fork extension");
    if (!pid) {
        if (setpgid(0, 0) || chdir(work.directory.c_str()) || dup2(input.reader.fd, 0) < 0 ||
            dup2(output.writer.fd, 1) < 0 || dup2(errors.writer.fd, 2) < 0 ||
            !bound(RLIMIT_CORE, 0) || !bound(RLIMIT_FSIZE, 0) || !bound(RLIMIT_NPROC, 0) ||
            !bound(RLIMIT_CPU, cpu)) _exit(126);
#ifdef __APPLE__
        // The shared cache prevents a small RLIMIT_AS on Apple Silicon.
        if (!bound(RLIMIT_STACK, 8 * 1024 * 1024)) _exit(126);
        for (int fd = 3; fd < max_fd; ++fd) ::close(fd);
#elif defined(__linux__)
        if (!bound(RLIMIT_AS, 256 * 1024 * 1024) || !sandbox.confine()) _exit(126);
#endif
        execve(args[0], args, env);
        _exit(127);
    }
    Child child(pid);
    output.writer.close();
    errors.writer.close();
    std::string reply;
    auto remaining = policy.max_payload_bytes;
    auto drain = [&](Descriptor& source, bool capture) {
        char buffer[4096];
        const auto n = read(source.fd, buffer, sizeof(buffer));
        if (n < 0 && retry_io()) return;
        check(n >= 0, "Extension pipe failure");
        if (!n) source.close();
        const auto size = static_cast<std::size_t>(n);
        check(size <= remaining, "Extension output limit exceeded");
        remaining -= size;
        if (capture) reply.append(buffer, size);
    };
    for (;;) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
        check(left > 0, "Extension timed out");
        const bool eof = output.reader.fd < 0 && errors.reader.fd < 0;
        if (eof && child.finished()) {
            check(request.empty(), "Short snapshot write");
            return reply;
        }
        pollfd fds[]{{input.writer.fd, POLLOUT, 0}, {output.reader.fd, POLLIN, 0}, {errors.reader.fd, POLLIN, 0}};
        const int timeout = static_cast<int>(left);
        const int ready = poll(fds, 3, eof ? std::min(2, timeout) : timeout);
        if (ready < 0 && errno == EINTR) continue;
        check(ready >= 0, "Extension poll failure");
        if (fds[1].revents) drain(output.reader, true);
        if (fds[2].revents) drain(errors.reader, false);
        if (fds[0].revents) {
            // Keep our copy of the read end until the last write. Early exit
            // cannot signal SIGPIPE to the editor or block the deadline.
            const auto n = write(input.writer.fd, request.data(), request.size());
            if (n < 0 && retry_io()) continue;
            check(n > 0, "Short snapshot write");
            request.remove_prefix(static_cast<std::size_t>(n));
            if (request.empty()) {
                input.writer.close();
                input.reader.close();
            }
        }
    }
}
#else
std::string run_helper(const std::filesystem::path&, const std::string&, std::string_view, const ExtensionPolicy&) {
    throw std::runtime_error("Extension isolation unavailable on this platform");
}
#endif

}  // namespace

std::string ExtensionManifest::sha256() const {
    check(identifier(extension_id) && identifier(version) && schema_version == 1 &&
          entrypoint_sha256.size() == 64 && entrypoint_sha256.find_first_not_of("0123456789abcdef") ==
          std::string::npos, "Invalid extension manifest");
    std::string canonical = "1\n" + extension_id + "\n" + version + "\n" + entrypoint_sha256 + "\n";
    for (auto cap : requested_capabilities) {
        canonical += name(cap);
        canonical += '\n';
    }
    return input_sha256(canonical);
}

EditorExtensionHost::EditorExtensionHost(GuiDocument& document, ExtensionManifest manifest,
                                         ExtensionPolicy policy, Verifier verify)
    : doc_(document), manifest_(std::move(manifest)), policy_(std::move(policy)), verify_(std::move(verify)) {
    check(policy_.manifest_sha256 == manifest_.sha256(), "Unapproved manifest");
    for (auto cap : policy_.user_approved_policy) {
        name(cap);
        if (manifest_.requested_capabilities.contains(cap)) grants_.insert(cap);
    }
    const auto& p = policy_;
    check(p.left_um >= -extent && p.top_um >= -extent && p.right_um <= extent && p.bottom_um <= extent &&
          p.left_um < p.right_um && p.top_um < p.bottom_um, "Invalid bounds");
    check(p.max_operations && p.max_operations <= 1024 && p.max_steps && p.max_steps <= 4096 &&
          p.max_payload_bytes && p.max_payload_bytes <= 1024 * 1024 &&
          p.timeout.count() > 0 && p.timeout.count() <= 5000, "Invalid extension limits");
}

ExtensionPreview EditorExtensionHost::propose(const std::filesystem::path& path, const Selection& selection) {
    return preview(selection, [&](std::string_view request) {
        return run_helper(path, manifest_.entrypoint_sha256, request, policy_);
    });
}

ExtensionPreview EditorExtensionHost::propose_for_test(std::string_view image, const Selection& selection,
                                                       const TestAction& action) {
    pending_.reset();
    check(!image.empty() && input_sha256(image) == manifest_.entrypoint_sha256, "Entrypoint digest mismatch");
    return preview(selection, action);
}

ExtensionPreview EditorExtensionHost::preview(const Selection& selection, const TestAction& action) {
    pending_.reset();
    check(!doc_.preview(), "Another command is staged");
    const auto base = doc_.snapshot();
    const auto hash = input_sha256(base.design->board);
    try {
        const auto pcb = read_kicad_pcb(base.design->board, UnknownBoardToken::Preserve);
        const auto request = snapshot(pcb, hash, grants_, selection, policy_);
        auto proposal = parse(action(request), hash, policy_, grants_);
        check(doc_.revision() == base.revision, "Document changed during execution");
        Batch batch(pcb, policy_);
        GuiCommand command;
        command.base_revision = base.revision;
        command.edits = batch.build(proposal);
        auto bytes = pcb.write_with_edits(command.edits);
        check(bytes != base.design->board, "Empty action");
        const auto after = read_kicad_pcb(bytes, UnknownBoardToken::Preserve);
        batch.validate(after);
        check(!verify_ || verify_(*base.design, after), "Preview verifier rejected action");
        check(doc_.revision() == base.revision && !doc_.preview(), "Stale preview");
        baseline_ = hash;
        result_ = input_sha256(bytes);
        audit_.push_back({"preview", policy_.manifest_sha256, hash, result_});
        pending_ = std::move(command);
        return {std::move(proposal), std::move(bytes), result_};
    } catch (...) {
        audit_.push_back({"reject", policy_.manifest_sha256, hash, hash});
        throw;
    }
}

std::string EditorExtensionHost::apply(std::string_view reviewed_sha256) {
    check(pending_ && reviewed_sha256 == result_, "Review the proposed board first");
    check(!doc_.preview() && doc_.revision() == pending_->base_revision &&
          input_sha256(doc_.snapshot().design->board) == baseline_, "Stale preview");
    doc_.stage(*pending_);
    try {
        check(input_sha256(doc_.preview()->board) == result_, "Command differs from preview");
        doc_.accept();
    } catch (...) {
        doc_.cancel();
        throw;
    }
    pending_.reset();
    applied_ = true;
    history_revision_ = doc_.revision();
    undo_hash_ = baseline_;
    redo_hash_ = result_;
    audit_.push_back({"apply", policy_.manifest_sha256, undo_hash_, redo_hash_});
    return redo_hash_;
}

std::string EditorExtensionHost::history(bool forward) {
    const auto& from = forward ? undo_hash_ : redo_hash_;
    const auto& to = forward ? redo_hash_ : undo_hash_;
    check(!from.empty() && !doc_.preview() && applied_ != forward && doc_.revision() == history_revision_ &&
          input_sha256(doc_.snapshot().design->board) == from, "Not the current extension command");
    if (forward) doc_.redo();
    else doc_.undo();
    applied_ = forward;
    history_revision_ = doc_.revision();
    pending_.reset();
    audit_.push_back({forward ? "redo" : "undo", policy_.manifest_sha256, from, to});
    return input_sha256(doc_.snapshot().design->board);
}

std::string EditorExtensionHost::undo() { return history(false); }
std::string EditorExtensionHost::redo() { return history(true); }

}  // namespace kr
