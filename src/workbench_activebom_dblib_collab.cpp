// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_activebom_dblib_collab.hpp"

#include "assembly_csv.hpp"
#include "kr/input_sha256.hpp"

#ifdef KR_DBLIB_GIT
#include <git2.h>
#endif
#ifdef KR_DBLIB_SQLITE
#include <sqlite3.h>
#endif

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <limits>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace kr::workbench {
namespace {
using detail::Row;
using std::int64_t;
using std::string;
using std::to_string;
using std::filesystem::path;
constexpr std::array<int64_t, 4> tiers{1, 10, 100, 1000};

void check(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}
bool present(const string& value) {
    return value.find_first_not_of(" \t\r\n") != string::npos && value.find('\0') == string::npos;
}
bool digest(const string& value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == string::npos;
}
int64_t integer(std::string_view text) {
    int64_t value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    check(result.ec == std::errc{} && result.ptr == text.data() + text.size(), "Invalid integer");
    return value;
}
bool flag(const string& text) {
    check(text == "1" || text == "0", "Invalid compliance status");
    return text == "1";
}
bool released(const Component& c) {
    return c.lifecycle == "Active" || c.lifecycle == "Approved";
}
void validate(const Component& c) {
    for (const auto* value :
         {&c.key, &c.mpn, &c.manufacturer, &c.package, &c.voltage, &c.power, &c.temperature})
        check(present(*value), "Missing required component parameter");
    check(released(c) || c.lifecycle == "NRND" || c.lifecycle == "EOL" ||
              c.lifecycle == "Obsolete",
          "Unknown lifecycle");
    check(digest(c.symbol_sha256) && digest(c.footprint_sha256) && digest(c.pinout_sha256),
          "Missing component digest");
    check(c.revision > 0 && c.stock >= 0 && *std::min_element(c.prices.begin(), c.prices.end()) >= 0,
          "Invalid offer or revision");
    for (const auto& key : c.approved)
        check(present(key) && key != c.key, "Invalid alternate");
}

string record(const Row& row) {
    string out;
    for (const auto& cell : row) {
        if (!out.empty()) out += ',';
        out += '"';
        for (char c : cell) {
            if (c == '"') out += c;
            out += c;
        }
        out += '"';
    }
    return out + "\n";
}

const Row columns{"key",           "mpn",         "manufacturer", "package",       "voltage",
                  "power",         "temperature", "lifecycle",    "symbol_sha256", "footprint_sha256",
                  "pinout_sha256", "rohs",        "reach",        "revision",      "stock",
                  "price1",        "price10",     "price100",     "price1000",     "approved"};

Row cells(const Component& c) {
    return {c.key,
            c.mpn,
            c.manufacturer,
            c.package,
            c.voltage,
            c.power,
            c.temperature,
            c.lifecycle,
            c.symbol_sha256,
            c.footprint_sha256,
            c.pinout_sha256,
            to_string(c.rohs),
            to_string(c.reach),
            to_string(c.revision),
            to_string(c.stock),
            to_string(c.prices[0]),
            to_string(c.prices[1]),
            to_string(c.prices[2]),
            to_string(c.prices[3]),
            record(Row(c.approved.begin(), c.approved.end()))};
}
Component decode(const Row& r) {
    check(r.size() == columns.size(), "Invalid component columns");
    Component c{r[0],
                r[1],
                r[2],
                r[3],
                r[4],
                r[5],
                r[6],
                r[7],
                r[8],
                r[9],
                r[10],
                flag(r[11]),
                flag(r[12]),
                integer(r[13]),
                integer(r[14]),
                {integer(r[15]), integer(r[16]), integer(r[17]), integer(r[18])},
                {}};
    const auto ids = detail::read_csv(r[19], "alternates");
    check(ids.size() <= 1, "Invalid alternate list");
    if (!ids.empty()) c.approved.insert(ids.front().begin(), ids.front().end());
    validate(c);
    return c;
}

void local_path(const path& file) {
    const auto name = file.string();
    check(present(name) && !name.starts_with("//") && !name.starts_with(R"(\\)") &&
              name.find("://") == string::npos && !name.starts_with("file:"),
          "Select a local path");
}

#ifdef KR_DBLIB_SQLITE
struct Database {
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db{nullptr, sqlite3_close};
    Database(const path& file, bool write) {
        local_path(file);
        sqlite3* raw = nullptr;
        const int rc = sqlite3_open_v2(
            file.string().c_str(), &raw,
            write ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY, nullptr);
        db.reset(raw);
        check(rc == SQLITE_OK, "Cannot open local database");
    }
    void exec(const string& sql) {
        check(sqlite3_exec(db.get(), sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK,
              "Database transaction failed");
    }
    auto prepare(const string& sql) {
        sqlite3_stmt* stmt = nullptr;
        check(sqlite3_prepare_v2(db.get(), sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK,
              "Invalid database schema");
        return std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>(stmt, sqlite3_finalize);
    }
    auto components() {
        auto query = prepare("SELECT * FROM components");
        check(sqlite3_column_count(query.get()) == static_cast<int>(columns.size()),
              "Invalid database columns");
        for (std::size_t i = 0; i < columns.size(); ++i)
            check(columns[i] == sqlite3_column_name(query.get(), static_cast<int>(i)), "Unexpected database column");
        return query;
    }
};

#endif

#ifdef KR_DBLIB_GIT
// Dedicated local bare repository. Build trees in memory without staging
// working files, invoking a shell, resolving remotes or using the wall clock.
template <auto Free, class T> auto handle(T* raw) {
    return std::unique_ptr<T, decltype(Free)>(raw, Free);
}
void git_ok(int status) {
    check(status >= 0, "Local Git operation failed");
}

struct Runtime {
    Runtime() { git_ok(git_libgit2_init()); }
    ~Runtime() { git_libgit2_shutdown(); }
};
using Blobs = std::map<string, string>;

struct Archive {
    Runtime runtime;
    std::unique_ptr<git_repository, decltype(&git_repository_free)> repo{nullptr, git_repository_free};
    string ref;
    Archive(const path& dir, const string& branch, bool create) : ref("refs/heads/" + branch) {
        local_path(dir);
        git_repository* raw = nullptr;
        if (create && !std::filesystem::exists(dir))
            git_ok(git_repository_init(&raw, dir.string().c_str(), 1));
        else
            git_ok(git_repository_open_bare(&raw, dir.string().c_str()));
        repo.reset(raw);
    }
    auto lookup(const string& revision, bool allow_missing = false) const {
        git_oid id{};
        git_commit* ptr = nullptr;
        if (revision.empty()) {
            const auto rc = git_reference_name_to_id(&id, repo.get(), ref.c_str());
            if (allow_missing && rc == GIT_ENOTFOUND) return handle<git_commit_free>(ptr);
            git_ok(rc);
        } else {
            check(revision.size() == GIT_OID_HEXSZ && present(revision), "Use a full Git commit ID");
            git_ok(git_oid_fromstr(&id, revision.c_str()));
        }
        git_ok(git_commit_lookup(&ptr, repo.get(), &id));
        return handle<git_commit_free>(ptr);
    }
    string write(const Blobs& files) const {
        const auto parent = lookup({}, true);
        git_treebuilder* raw = nullptr;
        git_ok(git_treebuilder_new(&raw, repo.get(), nullptr));
        const auto builder = handle<git_treebuilder_free>(raw);
        git_oid id{};
        for (const auto& [file, bytes] : files) {
            git_ok(git_blob_create_from_buffer(&id, repo.get(), bytes.data(), bytes.size()));
            git_ok(git_treebuilder_insert(nullptr, builder.get(), file.c_str(), &id, GIT_FILEMODE_BLOB));
        }
        git_ok(git_treebuilder_write(&id, builder.get()));
        git_tree* tree_ptr = nullptr;
        git_ok(git_tree_lookup(&tree_ptr, repo.get(), &id));
        const auto tree = handle<git_tree_free>(tree_ptr);
        git_signature* sig = nullptr;
        git_ok(git_signature_new(&sig, "Local review", "review@local.invalid", 0, 0));
        const auto author = handle<git_signature_free>(sig);
        const git_commit* parents[] = {parent.get()};
        git_ok(git_commit_create(&id, repo.get(), ref.c_str(), author.get(), author.get(), nullptr,
                                 "Local snapshot", tree.get(), parent ? 1 : 0, parents));
        return git_oid_tostr_s(&id);
    }
    string read(const string& revision, const string& file, bool optional = false) const {
        const auto tip = lookup(revision);
        git_tree* ptr = nullptr;
        git_ok(git_commit_tree(&ptr, tip.get()));
        const auto tree = handle<git_tree_free>(ptr);
        const auto* entry = git_tree_entry_byname(tree.get(), file.c_str());
        if (optional && !entry) return {};
        check(entry != nullptr, "Missing snapshot file");
        git_blob* raw = nullptr;
        git_ok(git_blob_lookup(&raw, repo.get(), git_tree_entry_id(entry)));
        const auto blob = handle<git_blob_free>(raw);
        if (!git_blob_rawsize(raw)) return {};
        return {static_cast<const char*>(git_blob_rawcontent(raw)), git_blob_rawsize(raw)};
    }
};
#else
struct Archive {
    Archive(const path& dir, const string&, bool) {
        local_path(dir);
        throw std::invalid_argument("Build with libgit2 to use local Git");
    }
    string write(const std::map<string, string>&) const { return {}; }
    string read(const string&, const string&, bool = false) const { return {}; }
};
#endif
} // namespace

bool has_local_git() {
#ifdef KR_DBLIB_GIT
    return true;
#else
    return false;
#endif
}
bool has_sqlite() {
#ifdef KR_DBLIB_SQLITE
    return true;
#else
    return false;
#endif
}

string pinout_digest(const AssemblyPinMap& pins) {
    check(!pins.empty(), "Missing pin map");
    string bytes;
    for (const auto& [number, signal] : pins) {
        check(present(number) && present(signal), "Unmapped pin");
        bytes += record({number, signal});
    }
    return input_sha256(bytes);
}
void DbLib::commit(Component c, const TemplateApproval& a) {
    validate(c);
    check(c.revision == a.revision && (!parts_.contains(c.key) || c.revision > parts_.at(c.key).revision),
          "Incorrect component revision");
    check(a.lifecycle_approved && present(a.reviewer) && released(c) && c.rohs && c.reach,
          "Component approval blocked");
    check(present(a.symbol_bytes) && present(a.footprint_bytes) &&
              input_sha256(a.symbol_bytes) == c.symbol_sha256 &&
              input_sha256(a.footprint_bytes) == c.footprint_sha256 &&
              pinout_digest(a.pins) == c.pinout_sha256,
          "Library content mismatch");
    parts_.insert_or_assign(c.key, std::move(c));
}
string DbLib::csv() const {
    string bytes = record(columns);
    for (const auto& [key, c] : parts_)
        bytes += record(cells(c));
    return bytes;
}
void DbLib::refresh_csv(std::string_view bytes) {
    const auto data = detail::read_csv(bytes, "components");
    check(!data.empty() && data.front() == columns, "Unknown component schema");
    decltype(parts_) next;
    for (std::size_t i = 1; i < data.size(); ++i) {
        auto c = decode(data[i]);
        check(next.emplace(c.key, std::move(c)).second, "Duplicate part key");
    }
    parts_.swap(next);
    templates_.clear();
}
#ifdef KR_DBLIB_SQLITE
void DbLib::save_sqlite(const path& file) const {
    Database db(file, true);
    string schema, values;
    for (const auto& col : columns) {
        schema += (schema.empty() ? "" : string(",")) + col + " TEXT NOT NULL";
        values += values.empty() ? "?" : ",?";
    }
    db.exec("BEGIN IMMEDIATE; CREATE TABLE IF NOT EXISTS components(" + schema + ", PRIMARY KEY(key));");
    db.components(); // Verify the target schema before replacing any rows.
    db.exec("DELETE FROM components");
    const auto insert = db.prepare("INSERT INTO components VALUES(" + values + ")");
    for (const auto& [key, c] : parts_) {
        int index = 0;
        for (const auto& value : cells(c))
            check(sqlite3_bind_text(insert.get(), ++index, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK,
                  "Bind failed");
        check(sqlite3_step(insert.get()) == SQLITE_DONE && sqlite3_reset(insert.get()) == SQLITE_OK,
              "Insert failed");
    }
    db.exec("COMMIT");
}
void DbLib::refresh_sqlite(const path& file) {
    Database db(file, false);
    const auto query = db.components();
    string data = record(columns);
    int rc = 0;
    while ((rc = sqlite3_step(query.get())) == SQLITE_ROW) {
        Row row;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            auto value = sqlite3_column_text(query.get(), static_cast<int>(i));
            check(value != nullptr, "Null component field");
            row.emplace_back(reinterpret_cast<const char*>(value), sqlite3_column_bytes(query.get(), static_cast<int>(i)));
        }
        data += record(row);
    }
    check(rc == SQLITE_DONE, "Snapshot read failed");
    refresh_csv(data);
}
#else
void DbLib::save_sqlite(const path&) const { throw std::invalid_argument("Build with SQLite to save parts"); }
void DbLib::refresh_sqlite(const path&) { throw std::invalid_argument("Build with SQLite to read parts"); }
#endif
void DbLib::add_template(const ManagedTemplate& pattern) {
    check(present(pattern.name) && pattern.version > 0 &&
          digest(pattern.symbol_sha256) && digest(pattern.footprint_sha256), "Invalid template");
    if (const auto it = templates_.find(pattern.name); it != templates_.end()) {
        const auto& old = it->second;
        check(pattern.version > old.version ||
              (pattern.version == old.version && pattern.symbol_sha256 == old.symbol_sha256 &&
               pattern.footprint_sha256 == old.footprint_sha256), "Use a new template revision");
    }
    templates_[pattern.name] = pattern;
}
string DbLib::save_git(const path& dir) const {
    string templates;
    for (const auto& [name, pattern] : templates_)
        templates += record({name, to_string(pattern.version), pattern.symbol_sha256, pattern.footprint_sha256});
    return Archive(dir, "components", true).write({{"components.csv", csv()}, {"templates.csv", templates}});
}
void DbLib::refresh_git(const path& dir, string commit) {
    Archive archive(dir, "components", false);
#ifdef KR_DBLIB_GIT
    if (commit.empty()) commit = git_oid_tostr_s(git_commit_id(archive.lookup({}).get()));
#endif
    DbLib next;
    next.refresh_csv(archive.read(commit, "components.csv"));
    for (const auto& row : detail::read_csv(archive.read(commit, "templates.csv", true), "templates")) {
        check(row.size() == 4 && !next.templates_.contains(row[0]), "Invalid template record");
        next.add_template({row[0], integer(row[1]), row[2], row[3]});
    }
    *this = std::move(next);
}
parts_db::Snapshot DbLib::snapshot(string utc) const {
    using F = parts_db::Field;
    std::vector<parts_db::Row> rows;
    for (const auto& [key, c] : parts_) {
        parts_db::List flags;
        if (c.rohs) flags.emplace_back("RoHS");
        if (c.reach) flags.emplace_back("REACH");
        rows.push_back({key,
                        {{F::MPN, c.mpn},
                         {F::Manufacturer, c.manufacturer},
                         {F::Lifecycle, c.lifecycle},
                         {F::PinoutSha256, c.pinout_sha256},
                         {F::FootprintRef, c.footprint_sha256},
                         {F::SymbolRef, c.symbol_sha256},
                         {F::ComplianceFlags, flags},
                         {F::ApprovedAlternates, parts_db::List(c.approved.begin(), c.approved.end())}}});
    }
    return {"local", input_sha256(csv()), std::move(utc), std::move(rows)};
}

namespace {
int64_t unit(const Component& part, int64_t quantity) {
    return part.prices.at(std::upper_bound(tiers.begin(), tiers.end(), quantity) - tiers.begin() - 1);
}
VariantCostPart identity(const Component& c) {
    return {c.manufacturer, c.mpn, c.package};
}
int64_t product(int64_t a, int64_t b) {
    check(b > 0 && a <= std::numeric_limits<int64_t>::max() / b, "Invalid or overflowing quantity");
    return a * b;
}
} // namespace

ActiveBom::ActiveBom(std::vector<Probe> links) {
    for (const auto& p : links) {
        check(digest(p.pinout_sha256) && present(p.key) && probes_.emplace(p.refdes, p).second,
              "Invalid design link");
        for (const auto& id : {p.refdes, p.schematic_id, p.pcb_id})
            check(present(id) && index_.emplace(id, p.refdes).second, "Ambiguous cross-probe");
    }
}
const Probe& ActiveBom::probe(std::string_view id) const {
    return probes_.at(index_.at(string(id)));
}

std::vector<BomRow> ActiveBom::rows(const DbLib& db, int64_t boards, const ComplianceReport* audit) const {
    std::map<string, int64_t> counts;
    for (const auto& [ref, p] : probes_)
        ++counts[p.key];
    std::vector<BomRow> result;
    for (const auto& [ref, p] : probes_) {
        const auto& c = db.parts().at(p.key);
        const auto required = product(counts.at(p.key), boards);
        const auto price = unit(c, required);
        BomRow row{p, c, boards, price, product(price, boards), Light::Green, {}, {}};
        auto alert = [&](const string& message, Light level = Light::Red) {
            row.alerts.push_back(message);
            row.light = std::max(row.light, level);
        };
        if (!released(c)) alert(c.lifecycle, c.lifecycle == "NRND" ? Light::Amber : Light::Red);
        if (!c.rohs) alert("RoHS");
        if (!c.reach) alert("REACH");
        if (c.stock < required) alert("Insufficient stock");
        if (c.pinout_sha256 != p.pinout_sha256) alert("Pinout changed");
        if (audit) {
            const auto it = std::find_if(audit->fitted.begin(), audit->fitted.end(), [&](const auto& f) {
                return f.reference == ref && f.assessment.part == identity(c);
            });
            if (it == audit->fitted.end() || it->assessment.rohs.status != ComplianceStatus::Pass ||
                it->assessment.reach.status != ComplianceStatus::Pass)
                alert("Missing or failed compliance evidence");
        }
        std::vector<std::pair<int64_t, string>> ranked;
        for (const auto& alt : c.approved) {
            if (!db.parts().contains(alt)) continue;
            const auto& candidate = db.parts().at(alt);
            const auto demand = product(counts[alt] + 1, boards);
            if (candidate.pinout_sha256 == p.pinout_sha256 && c.pinout_sha256 == p.pinout_sha256 &&
                candidate.package == c.package && candidate.footprint_sha256 == c.footprint_sha256 &&
                candidate.rohs && candidate.reach && released(candidate) &&
                candidate.stock >= demand)
                ranked.emplace_back(unit(candidate, demand), alt);
        }
        std::sort(ranked.begin(), ranked.end());
        for (const auto& item : ranked)
            row.alternates.push_back(item.second);
        result.push_back(std::move(row));
    }
    return result;
}

void ActiveBom::substitute(const DbLib& db, std::string_view id, const string& alternate, int64_t boards) {
    auto& p = probes_.at(probe(id).refdes);
    check(db.parts().at(alternate).pinout_sha256 == p.pinout_sha256, "Pinout SHA-256 mismatch");
    const auto live = rows(db, boards);
    const auto& choices = std::find_if(live.begin(), live.end(), [&](const auto& row) {
                              return row.probe.refdes == p.refdes;
                          })->alternates;
    check(std::find(choices.begin(), choices.end(), alternate) != choices.end(), "Alternate not eligible");
    p.key = alternate;
}
PlmBomSnapshot ActiveBom::plm(const DbLib& db, string revision, string variant, int64_t boards) const {
    std::vector<PlmBomLine> lines;
    for (const auto& row : rows(db, boards)) {
        const auto& c = row.part;
        lines.push_back({row.probe.pcb_id,
                         c.key,
                         to_string(c.revision),
                         {},
                         c.manufacturer,
                         c.mpn,
                         {c.approved.begin(), c.approved.end()},
                         {row.probe.refdes},
                         1,
                         variant,
                         false,
                         row.unit_micros,
                         0,
                         c.lifecycle});
    }
    return {std::move(revision), std::move(lines)};
}
namespace {
VariantCostOffer offer_for(const Component& c, const VariantCostRequest& request,
                           std::chrono::year_month_day date) {
    VariantCostOffer offer{identity(c), request.channel, c.key, request.currency, true, date, c.stock, 1, 1,
                           {}};
    for (std::size_t i = 0; i < tiers.size(); ++i)
        offer.breaks.push_back({tiers[i], c.prices[i]});
    return offer;
}

void placement(AssemblyVariantReport& assembly, const string& ref, const Component& c) {
    auto& part = assembly.parts.emplace_back();
    part.reference = ref;
    part.manufacturer = c.manufacturer;
    part.mpn = c.mpn;
    part.package = c.package;
}
} // namespace

AssemblyStockReport ActiveBom::allocate(const DbLib& db, const VariantCostRequest& request,
                                        std::chrono::year_month_day date,
                                        const std::map<string, AssemblyPinMap>& pins) const {
    AssemblyOrder order;
    order.oldest_quote = request.oldest_quote;
    order.as_of = request.as_of;
    auto& batch = order.batches.emplace_back();
    batch.board = "active";
    batch.boards = request.boards;
    std::set<string> offered;
    auto add = [&](const Component& c) {
        if (offered.insert(c.key).second) {
            const auto& map = pins.at(c.key);
            check(pinout_digest(map) == c.pinout_sha256, "Offer pinout mismatch");
            if (c.rohs && c.reach && released(c))
                order.offers.push_back({offer_for(c, request, date), map});
        }
    };
    for (const auto& row : rows(db, request.boards)) {
        const auto& c = row.part;
        const auto& link = row.probe;
        check(link.pinout_sha256 == c.pinout_sha256, "Design pinout mismatch");
        placement(batch.assembly, link.refdes, c);
        add(c);
        auto& approval = batch.by_reference[link.refdes];
        approval.pins = pins.at(c.key);
        for (const auto& key : row.alternates) {
            const auto& alt = db.parts().at(key);
            add(alt);
            approval.alternates.insert(identity(alt));
        }
    }
    return allocate_assembly_stock(order);
}

VariantCostReport ActiveBom::cost(const DbLib& db, const VariantCostRequest& request,
                                  std::chrono::year_month_day stock_date) const {
    AssemblyVariantReport assembly;
    std::vector<VariantCostOffer> offers;
    std::set<string> seen;
    for (const auto& [ref, p] : probes_) {
        const auto& c = db.parts().at(p.key);
        placement(assembly, ref, c);
        if (seen.insert(c.key).second) offers.push_back(offer_for(c, request, stock_date));
    }
    return calculate_variant_cost(assembly, request, offers);
}

ReviewSession::ReviewSession(string peer, string genesis)
    : peer_(std::move(peer)), genesis_(std::move(genesis)), session_(peer_, genesis_) {}
collab::Operation ReviewSession::edit(collab::Edit change) {
    const auto before = log().operations().size();
    auto op = session_.edit(std::move(change));
    remember(before);
    return op;
}
collab::Receipt ReviewSession::receive(const collab::Operation& op) {
    const auto before = log().operations().size();
    const auto receipt = session_.receive(op);
    if (receipt == collab::Receipt::Accepted) remember(before);
    return receipt;
}

// The layout can supersede an edit. Only a review decision closes its record.
std::set<string> ReviewSession::excluded() const {
    std::set<string> result;
    for (const auto& [key, entry] : reviews_) {
        const auto choice = entry.decision;
        if (choice == Decision::Reject) {
            result.insert(key.first);
            result.insert(key.second);
        } else if (choice == Decision::AcceptLocal || choice == Decision::AcceptPeer) {
            const bool local = entry.conflict.winner.op_id.peer_id == entry.reviewer;
            result.insert(local == (choice == Decision::AcceptLocal) ? key.second : key.first);
        }
    }
    return result;
}

void ReviewSession::remember(std::size_t first) {
    const auto record_all = [&](const std::vector<collab::Conflict>& conflicts) {
        for (const auto& conflict : conflicts) {
            const ConflictKey key{conflict.winner.hash, conflict.displaced.hash};
            reviews_.try_emplace(key, ReviewEntry{conflict, Decision::Defer, {}, {}});
        }
    };
    record_all(log().concurrent_conflicts(first));
    const auto rejected = excluded();
    const auto inspect = [&](const CausalOpLog& history) {
        record_all(history.replay().conflicts);
        if (!rejected.empty()) record_all(history.replay(rejected).conflicts);
    };
    // A parent can release several buffered edits. Inspect each intermediate
    // layout for clearance conflicts before a later track can replace it.
    if (log().operations().size() > first + 1) {
        CausalOpLog prefix(genesis_);
        for (const auto& op : log().operations()) {
            prefix.receive(op);
            if (prefix.operations().size() > first) inspect(prefix);
        }
    } else {
        inspect(log());
    }
}

collab::BoardState ReviewSession::board() const {
    auto state = log().replay(excluded());
    state.conflicts.clear();
    for (const auto& [key, entry] : reviews_)
        if (entry.decision == Decision::Defer) state.conflicts.push_back(entry.conflict);
    return state;
}

void ReviewSession::resolve(const collab::Conflict& choice, Decision decision,
                            std::optional<collab::Edit> merge) {
    const ConflictKey key{choice.winner.hash, choice.displaced.hash};
    const auto it = reviews_.find(key);
    check(it != reviews_.end() && it->second.decision == Decision::Defer, "Stale conflict");
    if (decision == Decision::Defer) return;
    const auto& a = it->second.conflict.winner;
    const auto& b = it->second.conflict.displaced;
    auto staged = *this;
    auto& entry = staged.reviews_.at(key);
    if (decision == Decision::Merge) {
        const auto matches = [&](const collab::Operation& op) {
            return merge->entity == op.edit.entity && merge->change.index() == op.edit.change.index();
        };
        check(merge && (matches(a) || matches(b)),
              "Missing conflict merge");
        entry.merge_hash = staged.session_.edit(*merge).hash;
        for (const auto& conflict : staged.log().replay(excluded()).conflicts)
            check(conflict.winner.hash != entry.merge_hash && conflict.displaced.hash != entry.merge_hash,
                  "Merge still conflicts");
    } else if (decision == Decision::AcceptLocal || decision == Decision::AcceptPeer) {
        check((a.op_id.peer_id == peer_) != (b.op_id.peer_id == peer_), "Select an explicit merge");
    } else {
        check(decision == Decision::KeepBoth || decision == Decision::Reject, "Unknown decision");
    }
    entry.reviewer = peer_;
    entry.decision = decision;
    staged.remember(log().operations().size());
    *this = std::move(staged);
}

collab::LeaseGrant ReviewSession::acquire(const collab::RegionLease& request) {
    auto grant = manager_.acquire(request);
    if (request.peer_id == peer_) local_leases_known_ = true;
    active_.emplace(grant.id, ActiveLease{request, now_ + request.ttl_logical_ticks});
    return grant;
}
void ReviewSession::advance(collab::Tick tick) {
    manager_.advance(tick);
    now_ = tick;
    std::erase_if(active_, [&](const auto& entry) { return entry.second.expires <= tick; });
}
bool ReviewSession::release(const string& peer, collab::Tick id) {
    if (!manager_.release(peer, id)) return false;
    active_.erase(id);
    return true;
}
void ReviewSession::comment(string id, collab::Point point, string ref, string text) {
    check(present(id) && present(ref) && present(text), "Incomplete comment");
    auto& thread = threads_.try_emplace(id, Thread{point, ref, {}}).first->second;
    check(thread.point_nm == point && thread.refdes == ref, "Review anchor changed");
    thread.replies.push_back({peer_, std::move(text)});
}

// Lamport order is topological. Reintegrating in this total order also
// canonicalises checkpoint page boundaries independent of receipt order.
string ReviewSession::replay_bytes() const {
    check(!log().pending() && !log().rejected_pending(), "Incomplete causal history");
    auto ops = log().operations();
    std::sort(ops.begin(), ops.end(), [](const auto& a, const auto& b) { return a.op_id < b.op_id; });
    CollabSessionEngine ordered(peer_, genesis_);
    for (const auto& op : ops)
        check(ordered.receive(op) == collab::Receipt::Accepted, "Invalid causal history");
    check(ordered.log().replay(excluded()).sha256 == board().sha256, "Replay mismatch");
    std::ostringstream bytes;
    ordered.checkpoint(bytes);
    return bytes.str();
}
string ReviewSession::save_git(const path& dir) const {
    string comments;
    for (const auto& [id, t] : threads_)
        for (const auto& reply : t.replies)
            comments += record(
                {id, to_string(t.point_nm.x), to_string(t.point_nm.y), t.refdes, reply.peer, reply.text});
    string journal;
    for (const auto& [key, entry] : reviews_)
        journal += record({key.first, key.second, entry.conflict.code,
                           to_string(static_cast<int>(entry.decision)), entry.reviewer, entry.merge_hash});
    string leases = record({to_string(now_)});
    for (const auto& [id, lease] : active_) {
        const auto& req = lease.request;
        std::ostringstream bounds;
        bounds.imbue(std::locale::classic());
        if (const auto& box = req.region_bbox_mm)
            bounds << std::setprecision(std::numeric_limits<double>::max_digits10)
                   << box->left << ' ' << box->top << ' ' << box->right << ' ' << box->bottom;
        leases += record({req.peer_id, req.group, req.layer, to_string(lease.expires), bounds.str()});
    }
    const auto history = replay_bytes();
    return Archive(dir, "reviews", true)
        .write({{"session.log", history}, {"threads.csv", comments}, {"review.csv", journal},
                {"leases.csv", leases}, {"board.sha256", board().sha256}});
}
void ReviewSession::load_git(const path& dir, string revision) {
    Archive archive(dir, "reviews", false);
#ifdef KR_DBLIB_GIT
    if (revision.empty()) revision = git_oid_tostr_s(git_commit_id(archive.lookup({}).get()));
#endif
    ReviewSession next(peer_, genesis_);
    std::istringstream stream(archive.read(revision, "session.log"));
    next.session_.recover(stream);
    std::map<string, const collab::Operation*> ops;
    for (const auto& op : next.log().operations()) ops.emplace(op.hash, &op);
    for (const auto& r : detail::read_csv(archive.read(revision, "review.csv"), "review")) {
        check(r.size() == 6 && ops.contains(r[0]) && ops.contains(r[1]), "Invalid conflict key");
        const auto n = integer(r[3]);
        check(n >= 0 && n <= static_cast<int>(Decision::Reject), "Invalid review decision");
        const auto decision = static_cast<Decision>(n);
        check((decision == Decision::Defer ? r[4].empty() : present(r[4])) &&
              (decision == Decision::Merge ? ops.contains(r[5]) : r[5].empty()), "Invalid review record");
        ReviewEntry entry{{r[2], *ops.at(r[0]), *ops.at(r[1])}, decision, r[4], r[5]};
        check(next.reviews_.emplace(ConflictKey{r[0], r[1]}, std::move(entry)).second, "Duplicate review");
    }
    next.remember(0);
    check(next.board().sha256 == archive.read(revision, "board.sha256"), "Git board digest mismatch");
    for (const auto& r : detail::read_csv(archive.read(revision, "threads.csv"), "comments")) {
        check(r.size() == 6 && present(r[4]), "Invalid review thread");
        next.comment(r[0], {integer(r[1]), integer(r[2])}, r[3], r[5]);
        next.threads_.at(r[0]).replies.back().peer = r[4];
    }
    // Join both histories. A peer can work on a different local Git branch.
    check(!log().pending() && !log().rejected_pending(), "Incomplete local history");
    for (const auto& op : log().operations()) {
        const auto receipt = next.receive(op);
        check(receipt == collab::Receipt::Accepted || receipt == collab::Receipt::Duplicate,
              "Conflicting peer sequence");
    }
    for (const auto& [key, local] : reviews_) {
        auto& incoming = next.reviews_.try_emplace(key, local).first->second;
        if (incoming.decision == Decision::Defer) incoming = local;
        check(local.decision == Decision::Defer ||
              (local.decision == incoming.decision && local.reviewer == incoming.reviewer &&
               local.merge_hash == incoming.merge_hash), "Conflicting review decisions");
    }
    next.remember(next.log().operations().size());
    for (const auto& [id, thread] : threads_) {
        auto& other = next.threads_.try_emplace(id, thread).first->second;
        check(thread.point_nm == other.point_nm && thread.refdes == other.refdes, "Review anchor changed");
        for (const auto& reply : thread.replies)
            if (std::find(other.replies.begin(), other.replies.end(), reply) == other.replies.end())
                other.replies.push_back(reply);
    }
    const auto tick = [](const string& value) {
        collab::Tick result{};
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, result);
        check(parsed.ec == std::errc{} && parsed.ptr == end, "Invalid lease time");
        return result;
    };
    const auto leases = detail::read_csv(archive.read(revision, "leases.csv"), "leases");
    check(!leases.empty() && leases.front().size() == 1, "Missing lease time");
    next.advance(std::max(now_, tick(leases.front().front())));
    for (std::size_t i = 1; i < leases.size(); ++i) {
        const auto& row = leases[i];
        check(row.size() == 5, "Invalid lease");
        const auto expires = tick(row[3]);
        if (expires <= next.now_ || (row[0] == peer_ && local_leases_known_)) continue;
        collab::RegionLease request{row[0], {}, row[1], row[2], expires - next.now_};
        if (!row[4].empty()) {
            std::istringstream bounds(row[4]);
            bounds.imbue(std::locale::classic());
            auto& box = request.region_bbox_mm.emplace();
            check((bounds >> box.left >> box.top >> box.right >> box.bottom) && bounds.eof(), "Invalid bounds");
        }
        next.acquire(request);
    }
    // Restore the local leases once. A later import must not undo a release.
    next.local_leases_known_ = true;
    for (const auto& [id, lease] : active_) {
        auto request = lease.request;
        if (request.peer_id != peer_ || lease.expires <= next.now_) continue;
        request.ttl_logical_ticks = lease.expires - next.now_;
        next.acquire(request);
    }
    *this = std::move(next);
}
} // namespace kr::workbench
