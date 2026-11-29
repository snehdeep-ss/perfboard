// TidyStepRoom: the parts of T2.11 rule 5b (M8b2-T8b, the lead's rule of 2026-11-28) that the step's room for
// a label is made of: the places a label may take in step 2 and step 3, the quick look at a place on the
// router's grid, the search (rule 5d's too), and the rule that keeps a moved label. Shared by
// TidyStepRoom.cpp, TidyStepSearch.cpp and TidyStepSpots.cpp, and by their tests, by rule 5c's
// TidyStepSide.cpp, rule 5d's TidyStepPowerRoom.cpp and rule 5e's TidyStepTee.cpp; used nowhere else (not
// API). MakeRoomForLabels (TidyStep.hpp) is the entry.
#pragma once

#include "perfboard/schematic/RoutingGrid.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/TidyPage.hpp"
#include "perfboard/schematic/TidyParts.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// One place a label may take: its point and the way its text runs (its wire comes in from the other side).
struct LabelSpot
{
    PointNm atNm;
    Direction runs = Direction::k_Left;

    auto operator<=>(const LabelSpot&) const = default;
};

// The point one step before the label, where the wire that reaches it turns in (the search's goal).
[[nodiscard]] PointNm EntryOf(const LabelSpot& spot);

// Step 2's places: out along the pin's lane past its stub, on the lane or up to k_labelStaggerRows rows
// aside, the text running outward as at the pin. Nearest first: by the steps out, then the rows aside.
[[nodiscard]] std::vector<LabelSpot> StaggerSpots(const PinPlace& pin);

// Whether `point` is where the search starts: on the pin's stub, its ends included, or the first point past
// its end (the search's first step). No place or turn-in point may be there.
[[nodiscard]] bool IsWhereTheSearchStarts(const PinPlace& pin, PointNm point);

// Step 3's places: every grid point within k_labelFreePlaceSteps of the pin's end along x and along y, the
// text running along x either way (and outward when the pin points along y), in reading order; none whose
// point or turn-in point is on the pin's stub or the first point past its end. The search starts there: a
// place there would be reached with no wire, or would close the search's first step. B913 (M8b2-T8c): with
// `isOutward` only the places whose text runs the way the pin points out, else only the others (step 3 tries
// the first set first).
[[nodiscard]] std::vector<LabelSpot> NearSpots(const PinPlace& pin, bool isOutward);

// B913 (M8b2-T8c): whether `label` at `spot` would lie over its own pin's end or stub (the page's check
// leaves out the label's own net, so it would not find it): such a place is never tried.
[[nodiscard]] bool CoversOwnPin(const PinPlace& pin, const DrawnItem& label, const LabelSpot& spot);

// The page as a label's search sees it (rules 5b and 5e): every item of `rest` (the page's items but the
// label and its own stub), every part's body, pin ends and rooms (the own pin's room left out: the label may
// stand in it), the boxes of the open pins' labels to come (rule 2's reading, AddOpenPinLabels) and the walls
// round the drawing area of `size`.
[[nodiscard]] Canvas LabelCanvasOf(const PageDrawing& drawing, const std::vector<DrawnItem>& rest,
                                   const PinPlace& own, PageSize size);

// The same look for any item whose box at `spot` is `box` (rule 5d's power symbol, M8b2-T8d): its point and
// turn-in point as above, the box inside the drawing area and its grid points clear of other nets.
[[nodiscard]] bool GridAllowsBox(const RoutingGrid& grid, PageSize size, std::int32_t netId,
                                 const LabelSpot& spot, const Box& box);

// A first, quick look at a place on the router's grid (array reads, no canvas): its box is inside the drawing
// area (H2); its point and the point its wire turns in at are on no wall and on nothing of another net
// (`netId` is the label's net on the grid); every grid point under its box is inside the area and holds no
// other net's connection point, wire or label box.
[[nodiscard]] bool GridAllows(const RoutingGrid& grid, PageSize size, std::int32_t netId,
                              const DrawnItem& label, const LabelSpot& spot);

// A lone pin's label (T2.11 rule 5b): the label item at the end of its pin's stub, the stub the only wire of
// its net at the pin's end and at the label's point. The two items' places in the page's items, and its pin.
struct LoneLabel
{
    std::size_t label = 0;
    std::size_t stub = 0;
    const PinPlace* pin = nullptr;
};
// The lone label a finding names (`named`: its net and pin), or nullopt: no such label, a pin with no room,
// or a label of a lane or of a routed piece (its wire joins it to other pins of its net: the wiring's own,
// W5).
[[nodiscard]] std::optional<LoneLabel>
FindLoneLabel(const PageDrawing& drawing, const std::vector<DrawnItem>& items, const FindingLabel& named);

// Rule 5b's search, shared by rule 5d (M8b2-T8d: a power symbol placed again): the places of each pass that
// pass `quickLook` (array reads, no canvas) go to the wiring search from the end of the pin's stub at once
// (WireRouter: it reaches the nearest by its own prices). When the place it reaches is taken on the canvas
// (`isFree`), or it reaches none, every place left is looked at on the canvas once and the search runs again
// on the free ones (a taken place's stub closes points the search may need). `keep` makes the drawing with
// the item at the place reached and its wires and says whether it is kept; a place not kept is dropped, at
// most k_labelPlaceTries such places a step (a pass with `isNewStep` false shares the step before it), and
// no pass tries a place an earlier one dropped. The first drawing kept, or nullopt; `why` says why none was:
// k_FailsChecks when the search reached a free place that was not kept, k_WireMeetsAWall when every place it
// reached had its wire meet a wall as it is (MeetsAWall; such a place uses up a try, as one that fails its
// checks does), else k_NoPlace.
struct SpotPass
{
    std::vector<LabelSpot> spots;
    bool isNewStep = true;
};
struct SpotTests
{
    std::function<bool(const LabelSpot&)> quickLook;
    std::function<bool(const LabelSpot&)> isFree;
    std::function<std::optional<std::vector<DrawnItem>>(const LabelSpot&, const std::vector<WireNm>&)> keep;
    // The ways the search may leave the end of the pin's stub; empty: outward only (a label's stub goes on
    // straight). Rule 5d: outward or across (the stub may bend at its end).
    std::vector<Direction> leaves;
};
//
// M8b2-T8e: the grid's walls are rounded out (a text box, T2.8 rule 2), and a part's body box holds its pins
// with a margin (A3), so the search's start may be closed where the page as it is leaves it free (B919;
// multichannel_mixer's C4.2, whose stub ends inside its own part's body box). `walls` holds the page's walls
// as they are (StartWallsOf); the search opens, and only on its own copy of the grid: the points of the pin's
// own lane from its end out to the start and on while its own unit's body box holds them (the stub's way out
// of its own part, which the at-once drawing takes too), and the first point of each way it may leave the
// start; each only where no other wall as it is holds it (the own unit's body is not crossed sideways).
// Every place the search then reaches is judged by the boxes as they are (the canvas, the page's checks), and
// its wires by the walls as they are (MeetsAWall).
struct StartWalls
{
    std::vector<Box> others;    // every wall of the page as it is but the pin's own unit's body
    std::optional<Box> ownBody; // the pin's own unit's body box
};
[[nodiscard]] StartWalls StartWallsOf(const PageDrawing& drawing, const std::vector<DrawnItem>& rest,
                                      const PinPlace& pin);
// B929 item 3 (M8b2-T8f): whether the straight wire `wire` meets a wall of the page as it is (`walls`),
// anywhere along it and not only at grid points, so also a box narrower than a grid step that the grid rounds
// out over two points the search then opens, or a body box that lies between two grid points and closes
// neither (a wall's edge counts, as the grid closes it). The pin's own unit's body is met only when the wire
// passes inside it (its edge left out: A3's margin puts pin ends there) off the pin's own lane (its stub's
// way out of its own part is no meeting). SearchPlaces keeps no place whose wires meet a wall, and opens no
// start point whose step meets one; rule 5d's straight stub and rule 5e's tee are held to it too.
[[nodiscard]] bool MeetsAWall(const StartWalls& walls, const PinPlace& pin, const WireNm& wire);
[[nodiscard]] std::optional<std::vector<DrawnItem>>
SearchPlaces(const RoutingGrid& grid, const StartWalls& walls, const std::string& net, const PinPlace& pin,
             const std::vector<SpotPass>& passes, const SpotTests& tests, LabelNotMoved& why);

// Whether a label's move is kept: the findings after it (`found`) no longer name the label, are fewer than
// before it (`before`), and each of them was there before it. So a move never brings in a finding of its own.
[[nodiscard]] bool IsBetter(const std::vector<WiringFinding>& before, const std::vector<WiringFinding>& found,
                            const FindingLabel& named);

} // namespace perfboard::schematic::tidy_detail
