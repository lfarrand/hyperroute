// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr::cad {

enum class Capability {
    ReadBoard,
    WriteBoardTransactional,
    ReadSchematic,
    WriteSchematicTransactional,
    RegisterDrcProvider,
    RegisterUiWizard,
    RecordReplayScripts
};
using Capabilities = std::set<Capability>;
struct Manifest {
    std::string id;
    Capabilities requested;
};

using Nm = std::int64_t;
struct Point {
    Nm x, y;
    bool operator==(const Point&) const = default;
};
struct Footprint {
    Point at;
    std::string reference;
};
struct Pad {
    Point at;
    Nm width, height;
    std::string footprint, net;
};
struct Track {
    Point start, end;
    Nm width;
    std::string net, layer;
};
struct Arc {
    Point start, mid, end;
    Nm width;
    std::string net, layer;
};
struct Via {
    Point at;
    Nm diameter, drill;
    std::string net;
};
struct Zone {
    std::vector<Point> outline;
    std::string net, layer;
};
struct Symbol {
    Point at;
    std::string reference, value;
};
struct Net {
    std::string name;
};
struct Rule {
    std::string constraint;
    Nm minimum;
};

// Stable keys identify native objects across revisions.
template <class T> using Objects = std::map<std::string, T>;
struct Board {
    Objects<Footprint> footprints;
    Objects<Pad> pads;
    Objects<Track> tracks;
    Objects<Arc> arcs;
    Objects<Via> vias;
    Objects<Zone> zones;
    Objects<Net> nets;
    Objects<Rule> rules;
};
struct Schematic {
    Objects<Symbol> symbols;
    Objects<Net> nets;
    Objects<Rule> rules;
};
struct Design {
    Board board;
    Schematic schematic;
};
std::string board_sha256(const Board&);

enum class Severity { Info, Warning, Error };
struct Finding {
    std::string code;
    Severity severity;
    std::string message;
    Point witness;
};
// Data-only rule registration for untrusted extensions. Native providers are
// trusted host adapters and must be pure functions of the supplied snapshot.
enum class Measure { TrackWidth, ViaDrill, PadWidth };
struct MinimumCheck {
    Measure measure;
    Nm floor;
    std::string code;
    Severity severity;
    std::string message;
};
using Provider = std::function<std::vector<Finding>(const Board&)>;

enum class Kind { Length, Choice, Boolean, Checkbox };
struct Field {
    std::string name;
    Kind kind;
    std::string unit;
    Nm minimum{}, maximum{}; // inclusive, after conversion to nm
    std::set<std::string> choices;
};
using Form = std::vector<Field>;
using Inputs = std::map<std::string, std::string>;
using Values = std::map<std::string, std::variant<Nm, std::string, bool>>;
using Generator = std::function<void(Board&, const Values&)>;

class Transaction {
public:
    Board& board();
    Schematic& schematic();
    void abort() { aborted_ = true; }

private:
    friend class Platform;
    Transaction(Design& d, const Capabilities& grants) : draft_(d), grants_(grants) {}
    Design& draft_;
    const Capabilities& grants_;
    bool aborted_ = false;
};

// Owner-thread registry. Only the trusted editor dispatches by authenticated id,
// installs native functions and supplies the mandatory exact design verifier.
// Untrusted scripts are data only. No plugin code is loaded in this process.
class Platform {
public:
    using Verify = std::function<bool(const Design&)>;
    using Edit = std::function<void(Transaction&)>;
    explicit Platform(Design initial, Verify verify);
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;
    Platform(Platform&&) = default;
    void install(Manifest manifest, const Capabilities& approved);
    Board board(const std::string& id) const;
    Schematic schematic(const std::string& id) const;
    void edit(const std::string& id, const Edit& action);
    void undo(); // host only, restores the matching recorder position
    void register_minimum(const std::string& id, std::string name, MinimumCheck rule);
    void register_drc(const std::string& id, std::string name, Provider provider);
    std::vector<Finding> check(unsigned workers = 1) const;
    void register_wizard(const std::string& id, std::string name, Form form, Generator generate);
    // A straight RF signal track with optional launch pad and ground via rows.
    // The host chooses stable net keys and the extension supplies form values.
    void register_waveguide(const std::string& id, std::string name, std::string signal, std::string ground);
    Form form(const std::string& id, const std::string& name) const;
    Board preview(const std::string& id, const std::string& name, const Inputs& inputs);
    void apply(const std::string& id, const std::string& name, const Inputs& inputs);
    std::string recording(const std::string& id) const;
    void replay(const std::string& id, std::string_view script);

private:
    struct Wizard {
        Form form;
        Generator generate;
    };
    struct Revision {
        Design design;
        std::string owner, commands;
    };
    const Capabilities& require(const std::string&, Capability) const;
    void verify(const Design&) const;
    void commit(const std::string&, const Design&, std::string);
    Board generate(const std::string&, const std::string&, const Inputs&);
    Verify verifier_;
    std::map<std::string, Capabilities> registry_;
    std::map<std::string, Provider> providers_;
    std::map<std::pair<std::string, std::string>, Wizard> wizards_;
    std::vector<Revision> history_;
    mutable bool busy_ = false;
};

} // namespace kr::cad
