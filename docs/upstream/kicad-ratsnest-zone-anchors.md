# KiCad bug report: a zone-to-zone ratsnest line can differ between processes

Written for KiCad's issue tracker (https://gitlab.com/kicad/code/kicad/-/issues), to be filed by the user
(BACKLOG B102, B145). The fix is our patch `patches/0003-ratsnest-zone-anchors-closest.patch`.

---

**Title:** Ratsnest: zone-to-zone anchors keep the last tested pair, chosen in memory-address order

**KiCad version:** master `b1d58a59a9a3da4d061ee3dc22ceba3d11812eb2` (2026-10-20), Linux, headless use of
pcbnew's board code (the same code runs in the GUI).

**What happens**

`RN_NET::OptimizeRNEdges()` (`pcbnew/ratsnest/ratsnest_data.cpp`), in `optimizeZoneToZoneAnchors`, moves the
ends of a ratsnest line between two zone pieces onto their outlines:

1. It builds pairs of candidate zone pieces from `a->Item()->ConnectedItems()` and
   `b->Item()->ConnectedItems()`, and sorts them by the distance between the centres of their bounding boxes.
2. For the first `c_polyPairsLimit` (3) pairs, every successful `ClosestSegmentsFast()` call **overwrites** the
   line's ends. So the line ends on the **last** pair tested, not the closest one. (Keeping the closest looks like
   the intent: `SHAPE_LINE_CHAIN::ClosestSegmentsFast` itself uses the same pattern and keeps the closest pair.)
3. `CN_ITEM::Connect()` (`pcbnew/connectivity/connectivity_items.h`) keeps `m_connected` sorted by pointer
   value (`std::lower_bound` on `CN_ITEM*`). So when pairs tie in step 1, their order, and the pair that comes
   last, follows memory addresses.

Result: the same board can get a different ratsnest line, and a different total ratsnest length, in another
process or after other work in the same process. The connections themselves never change.

**How we saw it**

Board: `demos/royalblue54L_feather/RoyalBlue54L-Feather.kicad_pcb` (263 teardrop zones). We move and turn a few
footprints through `BOARD_COMMIT` (no zone refill), then read the ratsnest:

- In a fresh process the total length was 176.93 mm, 29 times out of 29.
- In one long-lived process that opened and closed the board many times, it was 178.24 mm in 6 of 12 sessions.
- In fresh processes started with `GLIBC_TUNABLES=glibc.malloc.tcache_count=0:glibc.malloc.arena_max=1` (which
  changes the order of heap addresses), it was 178.24 mm in 2 of 14.

The only line that differs joins two teardrops on net `Net-(J6-Pin_2)` near (161.7, 103.2) mm: 0 mm long in one
case, 1.31 mm in the other. The number of unconnected items is the same (43) every time.

**Expected**

The same board gives the same ratsnest in every process, and a zone-to-zone line ends at the closest anchors
found.

**Suggested fix** (our patch)

Test every pair at least as close as the 3rd one (so ties at the limit are all tested), keep the pair with the
shortest line, and break ties by position, then by the zone layers (zone UUID, layer, outline index), never by
memory address. The change only moves the ends of zone-to-zone lines, and only toward shorter ones.
