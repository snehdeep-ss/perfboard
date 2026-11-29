// Made-up pages for the router's property and speed tests (M8b2-T5): seeded, the same in every process and on
// every machine (std::mt19937_64's numbers are fixed by the C++ standard; no std:: distribution is used,
// since those are not). A page is walls, pins with their stubs, lanes and terminals, and nets of them;
// RoutePage routes it and gives the drawn page in CheckWiring's form, with a KiCad-like join check (K1, K2)
// beside it.

#pragma once

#include "RouterTestSupport.hpp"
#include "perfboard/schematic/WireRouter.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

struct PagePin
{
    std::string net; // empty: an open pin (a room, no stub, never routed)
    PointNm endNm;
    Direction way = Direction::k_Right;
    std::int64_t stubSteps = 2; // its stub (a wire in its room) from its end; its terminal at the stub's end
    std::int64_t laneSteps = 3; // its room's lane points from its end: laneSteps + 1 points
};

struct Page
{
    std::vector<ScoredBoxNm> walls;
    std::vector<PagePin> pins;
    // Two pins of one net that are one piece from the start: side by side, facing one way, 2 steps apart, a
    // wire joining their stubs' ends, and one terminal on the middle of that wire, leaving the way they face.
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
};

// The page's nets, each a list of pieces (lone pins and the pairs; pin i is "P<i>.1"), in the order of their
// names; each piece with its pins' lane points as its room points.
std::vector<NetToRoute> NetsOf(const Page& page);

// A grid holding the page: walls, pin ends, stubs, lanes. `isReversed` puts everything in the other way
// round.
RoutingGrid GridOf(const Page& page, bool isReversed);

// A random page in columns 0 to 59, rows 0 to 39: 2 to 5 walls, 3 to 7 nets of 2 to 4 pins (a third of the
// nets start with a pair), 0 to 2 open pins.
Page RandomPage(std::uint64_t seed);

struct ChipPageSize
{
    std::int64_t chips = 0;
    std::int64_t netsOfThree = 0;
    std::int64_t netsOfTwo = 0;
};

// A page like a sheet of chips (4 across), each with 10 pins a side, lanes of 8 steps; nets of 3 pins and of
// 2 pins dealt at random to the pins, the rest open.
Page ChipPage(std::uint64_t seed, const ChipPageSize& size);

struct RoutedPage
{
    std::vector<RoutedNet> nets;
    SheetWiring drawn; // each net's wires pruned back to its pins, in KiCad's form, with every pin and room
    std::string text;  // the whole answer as text, for the byte-for-byte compares
    std::vector<std::vector<std::string>> pieces; // each net's pieces after the routing: their pins' symbols
};

RoutedPage RoutePage(const Page& page, bool isReversed, const RouterLimits& limits = k_startLimits);

// The KiCad-like join check: joins items as KiCad's connectivity does (K1: the same point; K2: a junction
// joins every wire through it) and says what it found wrong: a routed piece whose pins are apart, or two nets
// joined. Empty: all well.
std::vector<std::string> CheckJoins(const RoutedPage& routed);

} // namespace perfboard::schematic::test_support
