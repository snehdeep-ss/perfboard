// Transaction and per-op results, as plain C++ types that mirror
// proto/perfboard/engine/v2/perfboard_engine.proto (messages Transaction, CheckPolicy, OpResult, ErrorInfo).
// ApplyResult is in Session.hpp, which fills it.

#pragma once

#include "perfboard/kernel/Op.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::kernel {

// proto CheckPolicy: what to check after the ops. The ratsnest is always updated (`ratsnest` is always true
// here, whatever the caller sent: both JSON readers agree on that, M3-T4). `scopedDrc` checks the committed
// edit (M5-T9). `refillZones` (M5-T10) refills every copper pour after the ops, as its own journal entry; a
// transaction may then have no ops (a refill alone). Thumbnails come later (M9), so asking for one is
// rejected (UNSUPPORTED_CHECK) rather than silently ignored.
struct CheckPolicy
{
    bool ratsnest = true;
    bool scopedDrc = false;
    bool refillZones = false;
    bool renderThumbnail = false;

    bool operator==(const CheckPolicy&) const = default;
};

struct Transaction
{
    std::string branchId; // empty or "main": M2 has one branch (Q3)
    // The revision the caller expects the branch to be at; nullopt = don't check (proto: `optional`).
    std::optional<std::uint64_t> expectRevision;
    bool isAtomic = true; // all-or-nothing; the proto's `allow_partial` is its opposite (M3-T3)
    bool isDryRun = false;
    CheckPolicy checks;
    std::vector<Op> ops;
    std::string intent;

    bool operator==(const Transaction&) const = default;
};

// proto ErrorInfo: a problem the AI harness can act on.
struct ErrorInfo
{
    std::string code;    // stable: one of the codes in TransactionPlanner.hpp
    std::string message; // what is wrong, for people
    std::vector<ItemRef> involved;
    std::string hint; // what to do about it

    bool operator==(const ErrorInfo&) const = default;
};

// proto OpResult.
struct OpResult
{
    enum class Status : std::uint8_t {
        k_Ok,       // valid (and applied, unless the transaction is a dry run or was not committed)
        k_Rejected, // invalid: `error` says why
        k_Skipped,  // not applied because something else failed (atomic transaction, or a transaction error)
    };
    std::string opId;
    Status status = Status::k_Ok;
    std::optional<ErrorInfo> error; // set when k_Rejected
};

} // namespace perfboard::kernel
