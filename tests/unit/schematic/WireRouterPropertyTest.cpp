// schematic WireRouter (M8b2-T5): the property test of T2.8 (1,000 seeded pages of random walls, pins and
// nets: 0 findings of CheckWiring; a KiCad-like join check finds each piece's pins joined and no two nets
// joined; the same wires in two runs, with every input in the other order, and in every process: the digest
// of all 1,000 answers is pinned below, so a run on another machine or in another process that drew one point
// otherwise fails), and the router on sheets of the review designs' size, for its time (GoogleTest prints
// each test's milliseconds).

#include "RouterPages.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/schematic/WireRouter.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::CheckJoins;
using test_support::ChipPage;
using test_support::Page;
using test_support::RandomPage;
using test_support::RoutedPage;
using test_support::RoutePage;

// FNV-1a of the 1,000 pages' answers, one after the other (written by the first run on the laptop,
// 2026-11-22).
constexpr std::uint64_t k_thousandPagesDigest = 1791097947682117787ULL;

struct Tally
{
    std::int64_t joins = 0;
    std::map<std::string, std::int64_t> failures;
    std::int64_t visits = 0;
    std::int32_t maxVisits = 0;
};

void Count(const RoutedPage& page, Tally& tally)
{
    for (const RoutedNet& net : page.nets) {
        tally.joins += net.joins;
        for (const JoinAttempt& attempt : net.attempts) {
            tally.visits += attempt.visits;
            tally.maxVisits = std::max(tally.maxVisits, attempt.visits);
            if (attempt.failure) {
                ++tally.failures[std::string(ToString(*attempt.failure))];
            }
        }
    }
}

std::int64_t Failed(const Tally& tally)
{
    std::int64_t failed = 0;
    for (const auto& entry : tally.failures) {
        failed += entry.second;
    }
    return failed;
}

std::string Show(const Tally& tally)
{
    std::string text = std::format("joins {}", tally.joins);
    for (const auto& [failure, count] : tally.failures) {
        text += std::format(", {} {}", failure, count);
    }
    return text + std::format(", visits {} (most in one search {})", tally.visits, tally.maxVisits);
}

// Every check of the property on one routed page; the first fault found, or empty.
std::string FaultOf(const RoutedPage& page)
{
    const std::vector<WiringFinding> findings = CheckWiring(page.drawn);
    if (!findings.empty()) {
        return findings.front().kind + ": " + findings.front().text;
    }
    const std::vector<std::string> joins = CheckJoins(page);
    return joins.empty() ? std::string() : joins.front();
}

TEST(WireRouterPropertyTest, AThousandSeededPages)
{
    std::uint64_t digest = perfboard::core::k_fnvOffsetBasis;
    Tally tally;
    for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
        const Page page = RandomPage(seed);
        const RoutedPage first = RoutePage(page, false);
        EXPECT_EQ(FaultOf(first), "") << "seed " << seed;
        EXPECT_EQ(RoutePage(page, false).text, first.text) << "seed " << seed;
        EXPECT_EQ(RoutePage(page, true).text, first.text) << "seed " << seed;
        for (const char byte : first.text) {
            digest = perfboard::core::Fnv1a64Step(digest, static_cast<std::uint8_t>(byte));
        }
        Count(first, tally);
    }
    std::cout << "1,000 pages: " << Show(tally) << "; digest " << digest << "\n";
    EXPECT_GT(tally.joins, 0);
    EXPECT_EQ(digest, k_thousandPagesDigest);
}

TEST(WireRouterPropertyTest, ARecoveryUsbSizedSheet)
{
    // recovery_usb: 46 signal nets, 117 signal pins, 71 joins (T2.3's table). Here: 8 chips with 160 pins, 25
    // nets of 3 pins and 21 of 2 (117 pins, 71 joins), the other 43 pins open, lanes of 8 steps.
    const RoutedPage page = RoutePage(ChipPage(7, {8, 25, 21}), false);
    Tally tally;
    Count(page, tally);
    std::cout << "recovery_usb-sized sheet: " << Show(tally) << "\n";
    std::int64_t attempts = 0;
    for (const RoutedNet& net : page.nets) {
        attempts += static_cast<std::int64_t>(net.attempts.size());
    }
    EXPECT_EQ(attempts, 71);
    EXPECT_EQ(FaultOf(page), "");
}

TEST(WireRouterPropertyTest, ABeaconSizedDesign)
{
    // The beacon-like design: 2 sheets, 23 joins (T2.3's table). Here: 2 sheets of 3 chips, each with 4 nets
    // of 3 pins and 4 of 2 (12 joins a sheet, 24 in all).
    Tally tally;
    for (const std::uint64_t seed : {11U, 12U}) {
        const RoutedPage page = RoutePage(ChipPage(seed, {3, 4, 4}), false);
        Count(page, tally);
        EXPECT_EQ(FaultOf(page), "") << "seed " << seed;
    }
    std::cout << "beacon-sized design: " << Show(tally) << "\n";
    EXPECT_EQ(tally.joins + Failed(tally), 24);
}

} // namespace
