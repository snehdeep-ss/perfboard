// DsnText (D1-T13, D1-T14, D1-T16b) on small hand-made DSNs: track widths raised, every clearance given a
// margin (Freerouting's and the arc error), via padstacks resized
// or merged into one of the same size (also one that comes later in the file), per-layer vias left alone and
// counted, zone copper left out, the board's own unlocked tracks and vias made routable or left out (locked
// ones and the structure's via list untouched), and the hash without the file's first line.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DsnText.hpp"

#include <cstddef>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::dsn::DropWiring;
using perfboard::kicad::dsn::DropZoneCopper;
using perfboard::kicad::dsn::HashWithoutFirstLine;
using perfboard::kicad::dsn::MakeWiringRoutable;
using perfboard::kicad::dsn::Minimums;
using perfboard::kicad::dsn::RaiseToMinimums;

// KiCad writes the net classes' vias first, then the board's own: here the small via comes before the big
// one. (A function, not a std::string constant: that would be made before main(), where a throw can't be
// caught.)
std::string Dsn()
{
    return R"((pcb "/somewhere/board.dsn"
  (structure
    (via "Via[0-1]_600:300_um" "Via[0-1]_1500:600_um")
    (rule (width 200) (clearance 200))
  )
  (library
    (padstack "Via[0-1]_600:300_um"
      (shape (circle F.Cu 600))
      (shape (circle B.Cu 600))
      (attach off)
    )
    (padstack "Via[0-1]_1500:600_um"
      (shape (circle F.Cu 1500))
      (shape (circle B.Cu 1500))
      (attach off)
    )
  )
  (wiring
    (wire (polygon F.Cu 0 0 0 10 10 0 10) (net GND) (type protect))
    (wire (polygon B.Cu 0 0 0 10 10 0 10) (net GND))
    (wire (path F.Cu 250 0 0 10 10) (net A))
  )
)
)";
}

// A board's own tracks and vias as KiCad writes them (D1-T14): unlocked ones "protect", locked ones "fix";
// zone copper is a polygon; the structure lists the via padstacks with the same "(via " opening.
std::string WiringDsn()
{
    return R"((pcb "/somewhere/board.dsn"
  (structure
    (via "Via[0-1]_600:300_um")
  )
  (wiring
    (wire (polygon F.Cu 0 0 0 10 10 0 10) (net GND) (type protect))
    (wire (path F.Cu 250 0 0 10 10) (net A) (type protect))
    (wire (path B.Cu 250 0 0 5 5) (net B) (type fix))
    (via "Via[0-1]_600:300_um" 5 5 (net A) (type protect))
    (via "Via[0-1]_600:300_um" 7 7 (net B) (type fix))
  )
)
)";
}

std::size_t Count(const std::string& text, const std::string& part)
{
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

TEST(DsnTextTest, ARaisedViaMergesIntoALaterPadstackOfTheSameSize)
{
    std::vector<std::string> edits;
    // Widths: 300 µm / 0.75 = 400; clearance 250 + 2; vias at least 1500 µm with a 600 µm drill.
    const std::string raised = RaiseToMinimums(Dsn(), {300.0, 250.0, 1500.0, 600.0, 0.0}, edits);
    EXPECT_NE(raised.find("(rule (width 400) (clearance 252))"), std::string::npos) << raised;
    EXPECT_EQ(Count(raised, R"((padstack "Via[0-1]_1500:600_um")"), 1U) << raised;
    EXPECT_EQ(raised.find("600:300"), std::string::npos) << raised;
    EXPECT_NE(raised.find(R"((via "Via[0-1]_1500:600_um" "Via[0-1]_1500:600_um"))"), std::string::npos)
        << raised;
    ASSERT_EQ(edits.size(), 2U);
    EXPECT_EQ(edits[0],
              "1 widths raised to 400 um, 1 clearances raised by 2 um (2 um and the arc error) from at "
              "least 250 um");
    EXPECT_EQ(edits[1], "Via[0-1]_600:300_um -> Via[0-1]_1500:600_um");
}

// D1-T16b: on a board whose minimum clearance is 0 (multichannel) the rule went to Freerouting unchanged, and
// a track ended 0.1994 mm from a rounded pad under a 0.2 mm rule. Every clearance now gets 2 µm and the arc
// error, the net classes' and the small one between one part's SMD pads too.
TEST(DsnTextTest, EveryClearanceGetsTheMarginAndTheArcError)
{
    std::string dsn = Dsn();
    dsn.replace(
        dsn.find("(clearance 200))"), std::string("(clearance 200))").size(),
        "(clearance 200) (clearance 50 (type smd_smd)))\n    (class \"Wide\" A (rule (clearance 300)))");
    Minimums minimums;
    minimums.arcErrorUm = 5.0;
    std::vector<std::string> edits;
    const std::string raised = RaiseToMinimums(dsn, minimums, edits);
    EXPECT_NE(raised.find("(clearance 207) (clearance 57 (type smd_smd))"), std::string::npos) << raised;
    EXPECT_NE(raised.find("(rule (clearance 307))"), std::string::npos) << raised;
    ASSERT_FALSE(edits.empty());
    EXPECT_EQ(edits[0],
              "0 widths raised to 0 um, 3 clearances raised by 7 um (2 um and the arc error) from at "
              "least 0 um");
}

TEST(DsnTextTest, ARaisedViaWithoutATwinIsResizedInPlace)
{
    std::vector<std::string> edits;
    const std::string raised = RaiseToMinimums(Dsn(), {0.0, 0.0, 800.0, 0.0, 0.0}, edits);
    EXPECT_NE(raised.find(R"((padstack "Via[0-1]_800:300_um")"), std::string::npos) << raised;
    EXPECT_EQ(Count(raised, "(circle F.Cu 800)"), 1U);
    EXPECT_EQ(Count(raised, "(circle F.Cu 1500)"), 1U); // the big via is already over the minimum
    EXPECT_EQ(edits.back(), "Via[0-1]_600:300_um -> Via[0-1]_800:300_um");
}

TEST(DsnTextTest, PerLayerViasAreLeftAloneAndCounted)
{
    std::string dsn = Dsn();
    dsn.insert(dsn.find("  )\n  (wiring"), "    (padstack \"Via[0-1]_600.000000_600.000000:300.000000_um\"\n"
                                           "      (shape (circle F.Cu 600))\n      (attach off)\n    )\n");
    std::vector<std::string> edits;
    const std::string raised = RaiseToMinimums(dsn, {0.0, 0.0, 800.0, 0.0, 0.0}, edits);
    EXPECT_NE(raised.find("Via[0-1]_600.000000_600.000000:300.000000_um"), std::string::npos);
    EXPECT_EQ(edits.back(), "1 via padstacks with per-layer sizes left as they are");
}

TEST(DsnTextTest, OnlyProtectedZoneCopperIsLeftOut)
{
    std::vector<std::string> edits;
    const std::string dropped = DropZoneCopper(Dsn(), edits);
    EXPECT_EQ(dropped.find("(type protect)"), std::string::npos) << dropped;
    EXPECT_NE(dropped.find("(wire (polygon B.Cu"), std::string::npos); // not zone copper: kept
    EXPECT_NE(dropped.find("(wire (path F.Cu 250"), std::string::npos);
    EXPECT_EQ(edits, std::vector<std::string>{"1 zone copper polygons left out"});
}

// D1-T14 (B105): One-Air-Max's minimum drill (0.508 mm) is wider than its small vias' copper, so the raised
// via would have no ring and its hole would sit only the default clearance (0.1 mm) from other copper, not
// the hole clearance (0.127 mm): the ring grows to 0.029 mm (2 um over).
TEST(DsnTextTest, AViaGetsTheRingItsHoleClearanceNeeds)
{
    const std::string dsn = R"((pcb "/somewhere/board.dsn"
  (structure
    (via "Via[0-3]_500:300_um")
    (rule (width 200) (clearance 100))
  )
  (library
    (padstack "Via[0-3]_500:300_um"
      (shape (circle F.Cu 500))
      (shape (circle B.Cu 500))
      (attach off)
    )
  )
)
)";
    Minimums minimums;
    minimums.drillUm = 508.0;
    minimums.holeClearanceUm = 127.0;
    minimums.defaultClearanceUm = 100.0;
    std::vector<std::string> edits;
    const std::string raised = RaiseToMinimums(dsn, minimums, edits);
    EXPECT_NE(raised.find(R"((padstack "Via[0-3]_566:508_um")"), std::string::npos) << raised;
    EXPECT_EQ(Count(raised, "(circle F.Cu 566)"), 1U);
    minimums.holeClearanceUm = 80.0; // below the clearance: no ring needed beyond the drill
    edits.clear();
    EXPECT_NE(RaiseToMinimums(dsn, minimums, edits).find(R"((padstack "Via[0-3]_508:508_um")"),
              std::string::npos);
}

TEST(DsnTextTest, UnlockedTracksAndViasBecomeRoutable)
{
    std::vector<std::string> edits;
    const std::string routable = MakeWiringRoutable(WiringDsn(), edits);
    EXPECT_EQ(Count(routable, "(type route)"), 2U) << routable;
    EXPECT_NE(routable.find("(wire (path F.Cu 250 0 0 10 10) (net A) (type route))"), std::string::npos);
    EXPECT_NE(routable.find(R"((via "Via[0-1]_600:300_um" 5 5 (net A) (type route)))"), std::string::npos);
    EXPECT_EQ(Count(routable, "(type fix)"), 2U); // locked: left as they are
    EXPECT_NE(routable.find("(wire (polygon F.Cu 0 0 0 10 10 0 10) (net GND) (type protect))"),
              std::string::npos); // zone copper is DropZoneCopper's
    EXPECT_EQ(edits, std::vector<std::string>{"1 tracks and 1 vias handed over as routable"});
}

TEST(DsnTextTest, UnlockedTracksAndViasAreLeftOut)
{
    std::vector<std::string> edits;
    const std::string dropped = DropWiring(WiringDsn(), edits);
    EXPECT_EQ(dropped.find("(net A)"), std::string::npos) << dropped;
    EXPECT_EQ(Count(dropped, "(type fix)"), 2U);
    EXPECT_NE(dropped.find(R"((structure
    (via "Via[0-1]_600:300_um")
  ))"),
              std::string::npos)
        << dropped;
    EXPECT_NE(dropped.find("(wire (polygon F.Cu"), std::string::npos);
    EXPECT_EQ(Count(dropped, "\n"), Count(WiringDsn(), "\n") - 2); // each with its line
    EXPECT_EQ(edits, std::vector<std::string>{"1 tracks and 1 vias left out (routing from an empty board)"});
    std::vector<std::string> none;
    EXPECT_EQ(DropWiring(Dsn().substr(0, Dsn().find("(wiring")) + ")\n", none),
              Dsn().substr(0, Dsn().find("(wiring")) + ")\n"); // no wiring: nothing to do
    EXPECT_EQ(none, std::vector<std::string>{"0 tracks and 0 vias left out (routing from an empty board)"});
    std::vector<std::string> oneLine; // an entry on the "(wiring" line: only the entry goes
    EXPECT_EQ(DropWiring("(pcb x\n  (wiring (wire (path F.Cu 250 0 0 1 1) (net A) (type protect))\n  )\n)\n",
                         oneLine),
              "(pcb x\n  (wiring \n  )\n)\n");
}

TEST(DsnTextTest, TheHashLeavesOutTheFirstLineOnly)
{
    std::string moved = Dsn();
    moved.replace(0, moved.find('\n'), R"((pcb "/elsewhere/board.dsn")");
    EXPECT_EQ(HashWithoutFirstLine(moved), HashWithoutFirstLine(Dsn()));
    std::string changed = Dsn();
    changed.replace(changed.find("(width 200)"), 11, "(width 201)");
    EXPECT_NE(HashWithoutFirstLine(changed), HashWithoutFirstLine(Dsn()));
    EXPECT_EQ(HashWithoutFirstLine(Dsn()).size(), 64U);
}

} // namespace
