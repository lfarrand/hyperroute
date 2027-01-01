// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/collab_oplog.hpp"
#include "kr/compliance_audit.hpp"
#include "kr/parts_db_binding.hpp"
#include "kr/plm_bom_reconcile.hpp"

#include <array>
#include <filesystem>

namespace kr::workbench {

bool has_sqlite();
bool has_local_git();

enum class Light { Green, Amber, Red };
struct Component {
    std::string key, mpn, manufacturer, package, voltage, power, temperature;
    std::string lifecycle, symbol_sha256, footprint_sha256, pinout_sha256;
    bool rohs = false, reach = false;
    std::int64_t revision = 0, stock = 0;
    // Unit prices in millionths of the selected currency at 1/10/100/1000.
    std::array<std::int64_t, 4> prices{};
    std::set<std::string> approved;
    bool operator==(const Component&) const = default;
};
struct TemplateApproval {
    std::int64_t revision;
    std::string reviewer, symbol_bytes, footprint_bytes;
    AssemblyPinMap pins;
    bool lifecycle_approved;
};
std::string pinout_digest(const AssemblyPinMap&);

// The template revision is independent of the part revision.
struct ManagedTemplate {
    std::string name;
    std::int64_t version = 1;
    std::string symbol_sha256, footprint_sha256;
    void validate(const Component&, const TemplateApproval&) const;
};

class DbLib {
  public:
    // These explicit imports replace the snapshot only after validation.
    void refresh_csv(std::string_view);
    void refresh_sqlite(const std::filesystem::path&);
    void refresh_git(const std::filesystem::path&, std::string commit = {});
    std::string csv() const;
    void save_sqlite(const std::filesystem::path&) const;
    std::string save_git(const std::filesystem::path&) const;
    void commit(Component, const TemplateApproval&);
    void add_template(const ManagedTemplate&);
    const auto& templates() const { return templates_; }
    const auto& parts() const { return parts_; }
    parts_db::Snapshot snapshot(std::string published_utc) const;

  private:
    std::map<std::string, Component> parts_;
    std::map<std::string, ManagedTemplate> templates_;
};

struct Probe {
    std::string refdes, schematic_id, pcb_id, key, pinout_sha256;
};
struct BomRow {
    Probe probe;
    Component part;
    std::int64_t quantity, unit_micros, extended_micros;
    Light light;
    std::vector<std::string> alerts, alternates;
};

class ActiveBom {
  public:
    explicit ActiveBom(std::vector<Probe>);
    const auto& links() const { return probes_; }
    const Probe& probe(std::string_view ref_or_object) const;
    // Aggregate demand by part so stock and tier selection cover every placement.
    std::vector<BomRow> rows(const DbLib&, std::int64_t boards,
                             const ComplianceReport* audit = nullptr) const;
    void substitute(const DbLib&, std::string_view ref_or_object, const std::string& alternate,
                    std::int64_t boards = 1);
    PlmBomSnapshot plm(const DbLib&, std::string revision, std::string variant, std::int64_t boards) const;
    // Allocate one shared stock pool with concrete, independently checked pin maps by part key.
    AssemblyStockReport allocate(const DbLib&, const VariantCostRequest&,
                                 std::chrono::year_month_day stock_date,
                                 const std::map<std::string, AssemblyPinMap>& pins) const;
    VariantCostReport cost(const DbLib&, const VariantCostRequest&,
                           std::chrono::year_month_day stock_date) const;

  private:
    std::map<std::string, Probe> probes_;
    std::map<std::string, std::string> index_;
};

struct Comment {
    std::string peer, text;
    bool operator==(const Comment&) const = default;
};
struct Thread {
    collab::Point point_nm;
    std::string refdes;
    std::vector<Comment> replies;
    bool operator==(const Thread&) const = default;
};
struct ActiveLease {
    collab::RegionLease request;
    collab::Tick expires;
};
enum class Decision { AcceptLocal, AcceptPeer, Merge, Defer, KeepBoth, Reject };
using ConflictKey = std::pair<std::string, std::string>;
struct ReviewEntry {
    collab::Conflict conflict;
    Decision decision = Decision::Defer;
    std::string reviewer;
    std::string merge_hash;
};

class ReviewSession {
  public:
    explicit ReviewSession(std::string peer, std::string genesis);
    collab::Operation edit(collab::Edit);
    collab::Receipt receive(const collab::Operation&);
    const CausalOpLog& log() const { return session_.log(); }
    collab::BoardState board() const;
    const auto& reviews() const { return reviews_; }
    const auto& peer() const { return peer_; }
    // Conflict identity is the exact pair of operation hashes. Stale choices fail.
    void resolve(const collab::Conflict&, Decision, std::optional<collab::Edit> merge = {});
    collab::LeaseGrant acquire(const collab::RegionLease&);
    void advance(collab::Tick);
    bool release(const std::string& peer, collab::Tick id);
    auto now() const { return now_; }
    const auto& leases() const { return active_; }
    void comment(std::string id, collab::Point point_nm, std::string refdes, std::string text);
    const auto& threads() const { return threads_; }
    std::string replay_bytes() const;
    std::string save_git(const std::filesystem::path&) const;
    void load_git(const std::filesystem::path&, std::string commit = {});

  private:
    void remember(std::size_t first);
    std::set<std::string> excluded() const;
    std::map<ConflictKey, ReviewEntry> reviews_;
    std::string peer_, genesis_;
    CollabSessionEngine session_;
    RegionLeaseManager manager_;
    collab::Tick now_ = 0;
    bool local_leases_known_ = false;
    std::map<collab::Tick, ActiveLease> active_;
    std::map<std::string, Thread> threads_;
};
} // namespace kr::workbench
