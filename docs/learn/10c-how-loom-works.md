# Chapter 10c: How Loom routes a board, and why any router can leave wires out

Chapter 10 met the road crew we hire, Freerouting. Since then perfboard has grown its own crew: **Loom**. This chapter
walks through what Loom does, step by step, in the order the engine really does it. Then it answers a fair question:
*if a router is an algorithm, how can it leave some wires unconnected?*

**Contents:** 1. First, who does what · 2. The whole flow on one page · 3. Step by step · 4. The same steps in our code ·
5. Why a router can leave wires out · 6. Why Loom leaves some today · 7. Where this lives in perfboard · 8. Check
yourself

---

## 1. First, who does what

Loom doesn't place parts. Two different workers share the job:

- **The seating planner** (the placement search, chapter 9) decides where every part sits. It tries thousands of small
  moves, keeps the ones that make the rubber bands shorter, and never lets two parts overlap.
- **Loom** (the router) takes the seated board and turns every rubber band into real copper.

So "place and route" is two steps, one after the other. This chapter is the second step.

## 2. The whole flow on one page

Picture a city. The houses are built (the parts are placed). Loom must build a road for every pair of houses that need
one. The city has two floors, like a two-storey car park: the top copper layer and the bottom one. A **via** is a lift
between the floors.

Loom works like a careful city office with two teams: **a planner with a rough map**, and **a painter who paints the real
roads**.

```
 the seated board
       |
 1. To-do list:      which pins must be joined            (200 trips on the mixer)
 2. Rule book:       how wide, how far apart, which floors
 3. Rough map:       2 mm squares, lanes counted per street
 4. Plan every trip: cheapest way on the map; busy streets get tolls
 5. Order:           most crowded trips first, then the shortest
 6. Paint:           the painter follows each plan on the real board
 7. Second chance:   a new plan for the ones left; the painter may nudge others aside
 8. Hand over:       all roads added to the board in one step; the inspector checks
       |
 the routed board (and a list of what is still missing)
```

## 3. Step by step

### Step 1. The to-do list

A **net** is a group of pins that must all be joined, like "every pin that touches ground". A net with 4 pins needs 3
roads (join pin 1 to 2, then 3 to one of those, then 4). Loom joins each net by the shortest tree: start at one pin, add
the nearest pin not yet joined, repeat.

*On the mixer board:* 81 nets become **200 trips** to make.

### Step 2. The rule book

Before planning, Loom reads the city's traffic code from KiCad itself: how wide each road must be, how big a gap it keeps
from other roads, and how big a lift (via) is. It also reads which floors a road may use. For example, a board can say
"ground may have no lifts" or "this signal stays on the top floor". A floor that is one solid sheet of copper (a
**plane**) carries no roads at all.

If a net's pins sit only on floors it may not use, and it may not take a lift, there is no way at all. Loom doesn't try
it; it writes the net's name on the "not tried" list.

### Step 3. The rough map

Painting the real roads is slow, so the planner first works on a rough map. It lays a grid of squares over the board,
about **2 mm** each. For every street between two neighbouring squares, it counts how many lanes fit there: the width
of the street, less what pins and holes take.

*On the mixer:* 55 × 56 squares on each of 2 floors. Making the map and planning everything takes about **20 ms**.

### Step 4. Plan every trip

For each trip, the planner finds the cheapest way across the map, square by square. It is chapter 10's "pour water"
idea: spread out from the start, always taking the cheapest square not done yet, until you reach the finish. A step
costs 1, a lift costs 3.

Then the planner looks at the whole map. Where too many trips want the same street, it adds a **toll** and plans those
trips again. The toll doubles each round, so the trips that have another way take it. A street that stays crowded gets
dearer for good. After a few rounds nobody is over the limit, or the planner says where it still is. (This idea is
called PathFinder; chapter 10b tells its story.)

Two habits matter a lot, and we only learnt them by measuring (2026-11-08):

- **Each floor has a direction.** The top floor prefers east-west, the bottom floor north-south. Driving against the
  direction costs three times as much. So a trip that has to turn takes the lift and turns on the other floor. That is how a
  person routes a two-layer board too: both floors share the traffic.
- **Plan for half the lanes.** The painter can't pack roads as tightly as the map counts them, and lifts take room
  the map doesn't count. So the planner treats a street as full at 50 %. A street with room for only one lane (the gap
  between two pins) counts as full: plan through it only if there's no other way.

Without these two habits, the planner put nearly nine trips in ten on one floor, used almost no lifts, and the painter couldn't
follow: 36 to 45 of our placements' 200 trips were left. With them, 7 to 12. One careful tuning round (task M7-T12, by a
rule written down before the first try) then set the numbers above and the order below: 0 to 1 left.

### Step 5. The order

Order matters (chapter 10, section 4: whoever goes first can block the next). Loom paints first the trips whose
streets stayed most crowded in the plan, then the **shortest** ones. We first tried the longest first; measuring showed
shortest first leaves less than half as many trips out. A short trip has few ways to go, so it should get its road
before longer trips, which can still go around, fill the area. Same board, same order, every time.

### Step 6. Paint the roads

Now the painter works on the real board. Our painter is KiCad's own interactive router (called **PNS**, for push and
shove), the same one an engineer uses with a mouse. We drive it with no screen.

For each trip the painter:
1. starts at the first pin, on the floor the plan chose;
2. drives towards each **waypoint** of the plan (the places where the plan bends), going around anything in the way,
   like walking around parked cars;
3. where the plan changes floor, puts down a lift (a via), first nudged to a clear spot (kept off the pins);
4. finishes at the second pin.

The painter checks every gap against KiCad's rules as it paints, so whatever it paints is clean. If it can't reach the
end, it drops that road completely: no half-painted road is ever kept. Nothing on the real board changes yet: the
painter works on its own copy.

*On the mixer:* the painter finishes **191 to 198 of 200** trips here.

### Step 7. A second chance

The trips that failed get a new plan. The planner makes the streets where they failed dearer, so the new plan goes a
different way. Then the painter tries once more, and this time it may **shove**: push roads painted earlier a little to
the side to make room, as long as they stay joined and clean. Shoving is slower, so it is used only here.

*On the mixer:* this saves another 2 to 4 trips.

### Step 8. Hand over and inspect

All the painted roads are added to the board in **one** step, which can be undone exactly. The big copper floods
(ground pours) are refilled, and KiCad's inspector (the DRC, design rule check) checks the whole board.

*The result today (2026-11-08, after one tuning round), on KiCad's mixer demo:*

| Placement | Loom: left out | Loom: lifts | Loom: time | Copper errors | Freerouting: left out | Freerouting: time |
|---|---|---|---|---|---|---|
| The engineer's | 5 of 200 | 130 | 5.0 s | none | 5 | 26 s |
| Ours, seed 1 / 2 / 3 | 0 / 1 / 0 | 126 / 129 / 112 | 1.6 / 2.2 / 1.5 s | none | 0 / 0 / 0 | 14.5–15.3 s |

Before steps 3 to 7 existed (the painter alone, no plan, no lifts), Loom left 42 to 46. With the plan and its first
settings, 7 to 12. On the bigger One-Air-Max board (4 floors, 492 trips) Loom leaves 38 to 53 in about a minute;
Freerouting leaves 2 to 15 but takes 5 to 37 minutes. Section 6 says why Loom still leaves some.

## 4. The same steps in our code

Here is each step as it really is in perfboard's code, cut down to the lines that matter. `// ...` marks lines left
out, and in a few places a call is shown without the `Timed(...)` wrapper that only measures how long it took. The
comments are this chapter's, in plain words, not the files'. The file is named above each block. If a block here ever
differs from the file, the file is right: please fix this page.

### Step 1. The to-do list: the shortest tree of each net

```cpp
// src/perfboard/solvers/NetTrees.cpp
std::vector<Connection> NetTrees(const model::Board& board)
{
    std::vector<Connection> connections;
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        AddNetTree(board, {net}, connections); // every net in turn, always in the same order
    }
    return connections; // 200 trips on the mixer
}

void AddNetTree(const model::Board& board, const model::NetIndex net, std::vector<Connection>& connections)
{
    // ...
    isInTree[0] = true; // the tree starts at the net's first pin
    for (std::size_t step = 1; step < count; ++step) {
        std::size_t pick = count;
        for (std::size_t i = 0; i < count; ++i) { // look at every pin not joined yet
            if (isInTree[i]) {
                continue;
            }
            const std::int64_t distance = DistanceSquared(positions[added], positions[i]);
            if (distance < best[i]) { // is the pin we just joined nearer to it than any before?
                best[i] = distance;
                parent[i] = added;
            }
            if (pick == count || best[i] < best[pick]) {
                pick = i; // the pin nearest to the tree so far
            }
        }
        isInTree[pick] = true; // join it to the tree...
        added = pick;
        connections.push_back({net, {pads[parent[pick]]}, {pads[pick]}}); // ...and that's one trip
    }
}
```

### Step 2. The rule book: ask KiCad's own inspector

Loom doesn't read the rules itself. It makes a pretend track of the net, far off the board, and asks KiCad's DRC
"would you allow this?", floor by floor. KiCad's answer is the rule.

```cpp
// src/perfboard/kicad/LayerLimits.cpp
for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
    const std::uint64_t bit = std::uint64_t{1} << static_cast<unsigned>(facts.copperLayers[i].number);
    items.track.SetLayer(static_cast<PCB_LAYER_ID>(facts.copperLayers[i].number)); // the pretend track on this floor
    items.track.SetWidth(static_cast<int>(facts.SizesFor(net, i).trackWidth.GetValue())); // with the net's width
    if ((open & bit) != 0 && IsDisallowed(drc, items.track, DRC_DISALLOW_TRACKS)) {
        trackLayers &= ~bit; // KiCad says no: this floor is closed to the net
    }
}
bool canHaveVias = !IsDisallowed(drc, items.via, DRC_DISALLOW_VIAS); // and a pretend via: lifts allowed?
// ...

bool IsDisallowed(DRC_ENGINE& drc, const BOARD_ITEM& item, const int flags)
{
    // The very question KiCad's own checker asks about every real item.
    const DRC_CONSTRAINT constraint = drc.EvalRules(DISALLOW_CONSTRAINT, &item, nullptr, UNDEFINED_LAYER);
    // ...
}
```

Widths and gaps come the same way: Loom asks KiCad's router what it would use if an engineer clicked on the pin.

```cpp
// src/perfboard/kicad/PnsHeadless.hpp
inline void ImportSizesAt(ScreenFreeIface& iface, PNS::ITEM* start, const PCB_LAYER_ID layer,
                          PNS::SIZES_SETTINGS& sizes)
{
    iface.SetStartLayerFromPCBNew(layer); // "the engineer starts on this floor"
    static_cast<void>(
        iface.ImportSizes(sizes, start, nullptr, start != nullptr ? start->Anchor(0) : VECTOR2I()));
}
```

A trip the rules leave no way at all is not tried:

```cpp
// src/perfboard/solvers/GlobalRouter.cpp
bool GlobalRouter::IsLayerRoutable(const Connection& connection, const std::uint64_t jobLayers) const
{
    const Search search = SearchFor(connection, jobLayers);
    // A floor to start on, a floor to end on, and either a lift or one floor both pins share.
    return search.starts != 0 && search.ends != 0 && (search.canVia || (search.starts & search.ends) != 0);
}
```

### Step 3. The rough map: square size and lanes per street

```cpp
// src/perfboard/solvers/RouteGrid.cpp
constexpr std::int64_t k_tracksAcrossCell = 4; // a square is four usual tracks wide...
// ...
const std::int64_t steps =
    ((k_tracksAcrossCell * m_pitchNm.GetValue()) + k_cellStepNm - 1) / k_cellStepNm;
m_cellNm = core::Nm(std::clamp(steps * k_cellStepNm, k_minCellNm, k_maxCellNm)); // ...kept between 1 and 2 mm

// The lanes of one street: walk across the strip between two square centres. Each gap between the things in
// the way (pins, holes) holds as many whole tracks as fit.
for (; i < covers.size() && covers[i].side == first.side && covers[i].index == first.index; ++i) {
    if (covers[i].fromNm > freeFromNm) {
        tracks += (covers[i].fromNm - freeFromNm) / pitchNm; // whole tracks in this gap
    }
    freeFromNm = std::max(freeFromNm, covers[i].toNm); // step past the thing in the way
}
tracks += std::max<std::int64_t>(0, laneNm + sizeNm - freeFromNm) / pitchNm; // and the gap after the last one
```

### Step 4. Plan every trip: pour water, prices and tolls

The search: always finish the cheapest place not done yet (this is Dijkstra's method, "pour water" with prices).

```cpp
// src/perfboard/solvers/GlobalRouter.cpp, in Find()
while (!m_heap.empty()) {
    const std::uint32_t node = PopCheapest(); // the cheapest place not done yet
    if (node % cells == search.endCell && ((search.ends >> (node / cells)) & 1U) != 0) {
        Walk(node, path); // reached the end pin, on a floor it has copper on: walk back for the path
        return true;
    }
    Expand(search, node, m_best[node]); // offer its four neighbours, and a lift, each at its price
}
return false; // the water never got there: no path on this map
```

The price of one step across a street holds three of this chapter's decisions:

```cpp
// src/perfboard/solvers/GlobalRouter.cpp
std::int64_t GlobalRouter::EdgeCost(const Search& search, const Crossing& crossing) const noexcept
{
    const std::size_t layer = crossing.edge / m_grid->GetCellCount();
    // Decision: each floor has a direction. With it a step costs 100, across it 300.
    const std::int64_t step = (m_isEastWest[layer] != 0) == crossing.isEast ? m_costs.step : m_costs.across;
    // ...
    // Tracks over the street's lanes (crossing.room is already the 50 % share, see Usable below).
    const std::int64_t over = used + search.demand - crossing.room;
    const std::int64_t present = search.isCounting ? m_present : m_costs.full;
    return step + history + (over > 0 ? over * present : 0); // the step, old tolls, today's toll
}

// Decision: plan for half the lanes, rounded down, so a one-lane street counts as full.
std::int32_t GlobalRouter::Usable(const std::int32_t room) const noexcept
{
    return (room * m_costs.roomSharePercent) / 100;
}

// In the constructor: which way each floor runs.
bool isEastWest = true; // the first floor open to roads runs east-west, the next north-south, ...
for (const model::CopperLayer& layer : facts.copperLayers) {
    m_isEastWest.push_back(isEastWest ? 1 : 0);
    isEastWest = layer.isClosedToTracks ? isEastWest : !isEastWest; // a solid plane floor doesn't count
}
```

The rounds, where the tolls rise:

```cpp
// src/perfboard/solvers/GlobalRouterPlan.cpp, in Plan()
while (plan.overflow > 0 && plan.rounds < options.maxRounds) {
    AddHistory(); // streets still crowded get dearer for good
    m_present = std::min(m_present * 2, k_maxCrowdingPrice); // today's toll doubles
    // ...
    RouteAgain(plan, searches); // plan again only the trips that use a crowded street
    plan.overflow = Overflow(); // how many tracks are still over, on the whole map
}
```

### Step 5. The order, and the plan as a few waypoints

```cpp
// src/perfboard/solvers/Waypoints.cpp, in DrawOrder()
const auto key = [&plan](const std::uint32_t i) {
    const GlobalPath& path = plan.paths[i];
    // Trips with no path last; then the most toll history, then the shortest, then the lower number.
    return std::make_tuple(path.steps.empty(), -plan.history[i], path.steps.size(), i);
};
std::ranges::sort(order, [&key](const std::uint32_t a, const std::uint32_t b) { return key(a) < key(b); });

// In ToDrawPath(): a waypoint only where the plan bends more than one square off the straight line.
for (std::size_t between = anchorStep + 1; between < k && isStraight; ++between) {
    isStraight = IsNearLine(anchor, target, grid.GetCellCentre(steps[between].cell), reachNm);
}
if (!isStraight) { // the plan bent before square k: a waypoint at the square before
    anchorStep = k - 1;
    anchor = grid.GetCellCentre(steps[anchorStep].cell);
    out.waypoints.push_back({anchor, layer});
}
```

### Step 6. Paint: KiCad's router, driven like a mouse

```cpp
// src/perfboard/kicad/PnsDrawing.cpp, in DrawPlanned()
// ... StartOnLayer(): pen down on the first pin, on the planned floor
for (const DrawWaypoint& waypoint : connection.waypoints) {
    // ...
    const auto next = static_cast<PCB_LAYER_ID>(waypoint.layer);
    if (next != layer) { // the plan changes floor here:
        const VECTOR2I place = Timed(attempt, [&] { return SnapVia(router, at, reachNm); }); // a clear spot
        isFollowing = PlaceVia(router, iface, attempt, start, place, layer, next);        // the lift
        layer = next;
    } else { // a bend in the plan:
        const int pnsLayer = iface.GetPNSLayerFromBoardLayer(layer);
        const VECTOR2I place = Timed(attempt, [&] { return SnapTrack(router, pnsLayer, at, reachNm); });
        isFollowing = PassWaypoint(router, attempt, place); // drive there, or pass it over if it can't
    }
    if (!isFollowing) {
        break;
    }
}
if (isFollowing && DriveToEnd(router, attempt, target->Anchor(0), target) && // reached the last pin...
    KeepIfSound(router, attempt, *start, *target, joined)) {                 // ...and broke nothing
    attempt.outcome = DrawOutcome::k_Drawn;
    // ...
    return attempt;
}
StopRouting(router, attempt); // decision: never keep a half-painted road
attempt.outcome = DrawOutcome::k_Failed;
```

A lift is placed with the very calls KiCad's router tool makes when an engineer presses `V` and clicks:

```cpp
// src/perfboard/kicad/PnsDrawing.cpp, in PlaceVia()
sizes.AddLayerPair(iface.GetPNSLayerFromBoardLayer(layer), iface.GetPNSLayerFromBoardLayer(next)); // from, to
router.UpdateSizes(sizes);
if (!router.IsPlacingVia()) {
    router.ToggleViaPlacement(); // "V": the road will end in a lift
}
static_cast<void>(MoveTo(router, attempt, at, nullptr)); // drive to the spot
// ...
Timed(attempt, [&] { return router.FixRoute(at, nullptr, false, false); }); // click: the road and lift are fixed
// ...
router.SwitchLayer(iface.GetPNSLayerFromBoardLayer(next)); // carry on, on the other floor
ImportSizesAt(iface, start, next, sizes); // that floor's own width and gap
router.UpdateSizes(sizes);
```

### Step 7. A second chance

```cpp
// src/perfboard/solvers/GlobalRouterPlan.cpp, in RouteAround()
for (const std::uint32_t i : order) { // each trip the painter couldn't finish:
    searches.push_back(SearchFor(connections[i], jobLayers));
    searches.back().isCounting = true;
    AddUse(plan.paths[i], searches.back(), -1);             // take its old path off the map
    Charge(plan.paths[i], searches.back(), m_costs.failed); // and make those streets dearer for good
}
for (std::size_t k = 0; k < order.size(); ++k) { // then plan each one again, the others counted
    GlobalPath& path = plan.paths[order[k]];
    if (Find(searches[k], path)) {
        AddUse(path, searches[k], +1);
    }
}

// src/perfboard/kernel/SessionLoom.cpp, in DrawAgain(): this time the painter may push others aside
const kicad::DrawTry attempt = DrawOne(router, plan, i, kicad::DrawMode::k_Shove);
```

### Step 8. The whole job, and the hand-over

```cpp
// src/perfboard/kernel/SessionLoom.cpp, in Session::RouteWithLoom()
LoomPlan plan(board, m_model, request.allowedLayers); // steps 1 to 4: the to-do list, the rules, the map, the plan
// ...
std::vector<kicad::TrackData> tracks;
if (auto stop = DrawAll(board, plan, stopReason, stats, timing, tracks)) { // steps 5 to 7, on the painter's copy
    return refuse(*std::move(stop)); // cancelled or out of time: the real board is untouched
}
// Step 8: every road onto the real board in ONE step that can be undone exactly; the floods refilled.
RouteResult imported =
    ImportTracksRoute(LoomRun(request, plan, tracks), tracks, request.intent, request.expectRevision);
```

After that, the DRC (KiCad's inspector) is a separate call: the caller asks for it, as the route bar and the MCP tool's
`check_drc` do.

## 5. Why a router can leave wires out

This is the heart of the question. An **algorithm** is a recipe. A recipe always finishes, but it doesn't always promise
the best result. Some recipes do promise it. Some can't.

**One wire: a solved problem.** "Pour water" always finds a road for one wire if a road exists. Guaranteed.

**Many wires: nobody knows a quick perfect recipe.** Every road you paint becomes a wall for the next. Think of packing a
car boot. Each bag fits on its own. Whether *all* the bags fit depends on the order and the way you turn each one. A
quick packer can leave one bag on the pavement although a perfect packing exists.

Could a computer just try every order? The mixer has 200 trips. The number of ways to order them has **375 digits**.
One-Air-Max's 492 trips: **1,113 digits**. A computer trying a billion orders a second since the Big Bang wouldn't have
made a dent. And the order is only one choice: each road can also take countless shapes. Scientists have proved a
simple version of this puzzle belongs to a family of problems that nobody can solve perfectly and quickly (chapter 10,
section 4).

So every real router, Freerouting and Loom alike, uses **good habits** (plan first, the right order, tolls, ripping up and
retrying) and **a limit on effort** (a number of rounds, or minutes). When the limit is reached, whatever isn't done stays
unconnected. A good router then says so honestly, as both of ours do: "11 of 200 unrouted", not silence.

**And sometimes there is no answer at all.** If two parts sit so close that the gap between them fits two roads on each
of the two floors, but six must pass, no recipe can route it. Remember the three-houses puzzle (chapter 10, section 2):
some drawings are impossible on one floor. Then the fix is to seat the parts differently (placement) or to add a floor
(layers), not a cleverer router.

So "left unrouted" means one of two things: **the router's habits weren't good enough in the time it had**, or **the
board can't be routed as it is placed**. A human engineer routes the mixer completely, so on that board it is the first.

## 6. Why Loom leaves some today

Loom is young. Freerouting has 20 years of habits; Loom has days. What it can't do yet:

1. **The map is rough.** A 2 mm square can't see that a street is narrower at one end. The painter then finds a street
   the plan thought was open.
2. **It nudges, but it doesn't rip up.** Freerouting can tear out a finished road, paint the stuck one, and repaint the
   torn one elsewhere ("please move your car", chapter 10, section 5), over many rounds. Loom only nudges, and only once.
   Real rip-up waits for our next measurements (BACKLOG B292).
3. **One second chance only.** Freerouting goes round and round until it stops improving.
4. **Its prices were tuned once, on one board.** Task M7-T12 tried 18 settings on the mixer, by a rule written before
   the first run so we couldn't fool ourselves. The mixer itself can flatter them; One-Air-Max, which the tuning never
   saw, is the honest test.

What Loom already does better: it's 5 to 10 times faster on the mixer, gives the same roads on every run, keeps every
road clean by KiCad's own rules, keeps to the board's own "which floor" rules, and its plan doubles as a crowding map
the seating planner can use later (milestone M6).

## 7. Where this lives in perfboard

| Step | Code |
|---|---|
| 1. To-do list | `src/perfboard/solvers/NetTrees.*` |
| 2. Rule book | `src/perfboard/kicad/RoutingReader.*`, `LayerLimits.*` (gives `model::RoutingFacts`) |
| 3. Rough map | `src/perfboard/solvers/RouteGrid.*` |
| 4. Plan, tolls, floor directions, half the lanes | `src/perfboard/solvers/GlobalRouter.*`, `GlobalRouterPlan.cpp` |
| 5. Order, and plans as waypoints | `src/perfboard/solvers/Waypoints.*` |
| 6. Paint | `src/perfboard/kicad/DetailRouter.*`, `PnsDrawing.*` (KiCad's PNS) |
| 7. Second chance | `GlobalRouter::RouteAround`, then shove mode |
| 8. Hand over | `src/perfboard/kernel/SessionLoom.cpp`, then `BoardEditor::ImportTracks` |

The decisions and their evidence: `docs/adr/0020-loom-draws-with-pns.md` and `docs/plan/milestones/M7-loom.md`.

## 8. Check yourself

1. A friend says: "Pour water always finds the shortest road, so a router built on it can never leave a wire out." What's
   wrong with that?
2. Why does Loom plan on a rough map first, instead of letting the painter go straight away?
3. Why does giving each floor a direction make the board easier to route?
4. On a two-floor board, 6 roads must pass between two parts, and the gap fits 2 on each floor. Will a better router
   fix it? What will?

**Hands-on:** route the mixer with Loom yourself and read its counts (planned, painted on plan, saved by the second
chance, still failed):

```bash
build/Release/bin/perfboard-engine run third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb tests/integration/requests/multichannel-loom.jsonl
```

Look for `"loom":` in the `route` line. Answers in [answers.md](answers.md).
