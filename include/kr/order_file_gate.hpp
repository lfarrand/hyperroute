// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_watch_review_pack.hpp"

#include <filesystem>
#include <map>

namespace kr {

inline constexpr char order_manifest_name[] = "order-approval-manifest.json";

enum class OrderCategory {
    Copper, Outline, Gerber, Drill, Bom, Placement, Ipc2581, Odb, Step, Drawing,
    Manifest, Netlist, Report, Other, Excluded
};
enum class OrderChange { Added, Modified, Unchanged, Removed };

const char* order_category_label(OrderCategory category);
const char* order_change_label(OrderChange change);

struct OrderApproval {
    std::string sha256, note, timestamp;
};

struct OrderFile {
    std::string path, sha256, preview, diff;
    std::uintmax_t bytes = 0;
    OrderCategory category = OrderCategory::Other;
    OrderChange change = OrderChange::Added;
    std::optional<OrderApproval> approval, previous;
    bool drifted = false;

    bool eligible() const {
        return !drifted && change != OrderChange::Removed && category != OrderCategory::Excluded;
    }
};

struct OrderScanOptions {
    // Exact relative names only. Hidden and unrecognised files require a decision.
    std::map<std::string, OrderCategory> classifications;
    std::string previous_manifest_json;
    ReviewVerifier verify_previous;
};

struct OrderExportOptions {
    bool require_complete_fab_set = false;
    std::string release_jobset_sha256;
    // Sign the 64 lowercase ASCII hex digits of SHA-256 over the exact UTF-8
    // bytes of the embedded "manifest" object, braces included. Keep JSON
    // escaping intact. The enclosing object carries the digest and signature.
    ReviewSigner sign;
};

class OrderFileGate {
public:
    // Scans once. Construct a fresh gate to review changed bytes. No approval is inherited.
    explicit OrderFileGate(const std::filesystem::path& root, const OrderScanOptions& options = {});
    const std::vector<OrderFile>& files() const { return files_; }
    const std::filesystem::path& root() const { return root_; }

    void approve(std::string_view path, std::string note, std::string timestamp);
    void revoke(std::string_view path);
    // Recheck approved bytes. Drift clears the approval and stays visible until rescan.
    void refresh();
    // Empty means ready at last check. Publication always checks again.
    std::string blocker(bool require_complete_fab_set) const;

    // Throws on refusal. Destination must be new, outside the input and in an existing
    // parent. A .zip suffix requests a stored ZIP with the Gerber reader's limits
    // (256 entries, 8 MiB per entry, 16 MiB total, including the manifest).
    // Use a directory for larger releases. Keep the
    // returned manifest independently as the trust anchor for unsigned packages.
    std::string export_approved_package(const std::filesystem::path& destination,
                                        const OrderExportOptions& options = {});

private:
    OrderFile& find(std::string_view path);
    std::string checked_bytes(OrderFile& file);
    std::filesystem::path root_;
    std::vector<OrderFile> files_;
};

// A signed manifest requires the host verifier. Providing one also rejects unsigned input.
bool verify_approved_package(const std::filesystem::path& package, std::string_view manifest_json,
                             const ReviewVerifier& verify = {});

}  // namespace kr
