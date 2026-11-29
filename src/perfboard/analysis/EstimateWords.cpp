#include "perfboard/analysis/EstimateWords.hpp"

namespace perfboard::analysis {

namespace {

// Each literal piece ends at a word's end, so the text reads whole.
EstimateWords MakePowerLoopsWords()
{
    EstimateWords words;
    words.estimate =
        "an estimate from pad centres and straight lines where the parts stand, not a field "
        "solver: a loop's length is capacitor + to the chip's pin plus the chip's ground pin to "
        "capacitor -, the least copper its tracks must cover; a proxy that grows with the loop's "
        "inductance, not the inductance";
    words.limitsBrief =
        "it reads where the parts stand, pad centre to pad centre, not the routed tracks, vias or "
        "planes; it gives a length, not an inductance, and finds regulators by their pin names only";
    words.heuristics.emplace_back(
        "hot loops are found by pin names (SW, LX, PH; PVIN, PVDD, PMID, SYS on a "
        "buck-boost, else VIN; PGND, PVSS, else GND, VSS) and refdes letters (L, C)");
    words.heuristics.emplace_back("the capacitor is the one with the shortest whole loop now, ties to the "
                                  "lower refdes");
    words.heuristics.emplace_back("only a buck's and a buck-boost's hot loops are measured; a boost, an "
                                  "inverting converter and a controller (gate-drive pins) are named, not "
                                  "measured");
    words.heuristics.emplace_back(
        "the area is half the length x the capacitor's pad gap, as if no plane were "
        "under the loop: printed, not used for any decision");
    words.cantKnow.emplace_back(
        "tracks, vias and planes: a routed track that wanders, a via in the loop or a "
        "return through a plane changes the real loop; none of it is read");
    words.cantKnow.emplace_back("inductance and frequency: no nH, no dB, no current, no edge rate");
    words.cantKnow.emplace_back(
        "more than one capacitor: parallel capacitors, their values and the bulk loop "
        "are not weighed");
    words.cantKnow.emplace_back("regulators of other shapes: SEPIC, Cuk, flyback, pins named otherwise and "
                                "modules with the inductor inside are not found");
    words.cantKnow.emplace_back(
        "only one side of a chip: a chip with an input and ground pair on each side of "
        "its switch pin gets the nearest pair");
    // The rule's sources: the parts' own datasheets, as docs/design/physics-estimates.md quotes them (M5 exit
    // check 20). Each speaks of its own chip; together they are the rule a hot loop is measured by.
    words.sources.push_back(
        {"datasheet", "TI, TPS62902 datasheet, SLVSFM1A", "§8.5.1 Layout Guidelines, p. 41",
         "The input capacitor should be placed as close as possible between the VIN and GND pin "
         "of TPS62902."});
    words.sources.push_back(
        {"datasheet", "TI, TPS62903-Q1 datasheet, SLVSG65A", "§9.6.1 Layout Guidelines, p. 43",
         "The input capacitor must be placed as close as possible between the VIN and GND pin "
         "of TPS62903-Q1."});
    words.sources.push_back({"datasheet", "TI, BQ25672 datasheet, SLUSEB9B",
                             "§11.1 Layout Guidelines, p. 133, Figure 11-1",
                             "2. Place the PMID input capacitors as close to PMID and GND as possible."});
    words.sources.push_back(
        {"datasheet", "TI, TPS564247 datasheet, SLUSEN2", "§10.1 Layout Guidelines, p. 20",
         "Keep the SW trace as physically short and wide as practical to minimize radiated "
         "emissions."});
    return words;
}

EstimateWords MakeReturnPathWords()
{
    EstimateWords words;
    words.estimate = "an estimate from the copper's geometry, not a field solver: a signal track's centre "
                     "line over no plane fill on the neighbour plane layers (a split, a void, the plane's "
                     "edge), and a signal via between two layers that share no plane with no return via or "
                     "capacitor within 5.08 mm";
    words.limitsBrief =
        "it guesses which nets are fast from their names and knows no edge rates, and a gap matters "
        "only for fast edges; a plane two layers away is named, not judged; copper drawn as shapes "
        "is not read";
    words.heuristics.emplace_back(
        "which nets are fast is a guess from net and class names (likely_fast): a gap "
        "matters only for fast edges, and on slow nets (I2C, a thermistor line) it "
        "is usually harmless");
    words.heuristics.emplace_back(
        "the band: 90 % of the return current flows within 6.31 x the height to the "
        "plane (our choice of 90 %)");
    words.heuristics.emplace_back("a void is reported only when its way round is longer than the band and "
                                  "longer than the crossing");
    words.heuristics.emplace_back(
        "a capacitor closes a layer change between two plane nets within 5.08 mm, as "
        "a via does (the source gives no number for a capacitor)");
    words.cantKnow.emplace_back("which signals are fast, their frequency, edge rate and impedance");
    words.cantKnow.emplace_back(
        "a plane two layers away is named (far_plane), not judged: such a finding may "
        "be harmless");
    words.cantKnow.emplace_back("the plane pair's own capacitance, a capacitor farther than 5.08 mm, and "
                                "whether a capacitor near a via reaches both planes");
    words.cantKnow.emplace_back(
        "a ground pour on the track's own layer (coplanar ground) is not a reference");
    words.cantKnow.emplace_back("a pour on a net no name rule can place (unknown_nets) is not a plane");
    words.cantKnow.emplace_back("a hole crossed lengthwise is quiet; at a T junction a stretch is "
                                "judged in parts");
    words.cantKnow.emplace_back("copper drawn as shapes is not in the copper; after a part moved, the "
                                "fills are the old placement's until a refill (fills_stale)");
    const std::string ti = "TI, High-Speed Interface Layout Guidelines, SPRAAR7J";
    words.sources.push_back({"app_note", ti, "§2.4, p. 6",
                             "Routing across a plane split or a void in the reference plane forces return "
                             "high-frequency current to flow around the split or void."});
    words.sources.push_back({"app_note", ti, "§2.4, p. 7",
                             "If routing over a plane-split is completely unavoidable, place stitching "
                             "capacitors across the split to provide a return path for the high-frequency "
                             "current."});
    words.sources.push_back({"app_note", ti, "§2.4, p. 8",
                             "Place these stitching vias symmetrically within 200 mils (center-to-center, "
                             "closer is better) of the signal transition vias."});
    words.sources.push_back(
        {"app_note", "TI, High-Speed Layout Guidelines, SCAA082A", "§2.5, p. 15 to 16",
         "Because of wrong via placement, especially with bus signals, slots in the ground "
         "plane can arise."});
    words.sources.push_back({"paper", "Johnson and Graham, High-Speed Digital Design (1993)",
                             "the ground-plane chapter",
                             "the return-current density under a track over a plane (page not checked: the "
                             "book was not read; the 90 % band built on it is ours)"});
    return words;
}

EstimateWords MakeTooThinWords()
{
    EstimateWords words;
    words.estimate =
        "an estimate from the copper's widths and the given currents, not a thermal simulation: "
        "each given net's narrowest track on each layer against the width its current needs at "
        "the given rise (calc::CalculateTrackWidth, Brooks and Adam's fit of IPC-2152's charts), "
        "with the stackup's copper thickness; a rise is a figure of the fit for a long track, not "
        "a temperature the copper reaches";
    words.limitsBrief =
        "the current is the one you gave, never known from the board; a pour beside the track, "
        "parallel tracks, vias and the heat around the track are not counted, and a short neck "
        "heats less than the fit says";
    words.heuristics.emplace_back(
        "a pour of the net on the layer is said as maybe harmless: it carries current "
        "too");
    words.heuristics.emplace_back(
        "a thin track whose centre line lies inside a pad or a fill of its own net on "
        "its layer (sampled every 0.1 mm; fills only when not stale) is not judged");
    words.heuristics.emplace_back(
        "a rise by the fit over 3 times the allowed one is read as far too thin, not "
        "as a temperature");
    words.heuristics.emplace_back("copper outside 0.5 to 3 oz is said, not refused");
    words.cantKnow.emplace_back("the current: given by the caller, never known from the board; a net with no "
                                "current reads not checked");
    words.cantKnow.emplace_back(
        "inner layers heat differently: only 2 oz has a sourced fit, other weights read "
        "not checked");
    words.cantKnow.emplace_back(
        "the copper weight: the stackup's as drawn; a fab's plating on outer layers is "
        "not known");
    words.cantKnow.emplace_back("a second track in parallel, or the net's copper on another layer, carries "
                                "current too: not seen");
    words.cantKnow.emplace_back("a short neck heats less than a long thin track: each finding gives its thin "
                                "tracks' lengths");
    words.cantKnow.emplace_back("vias and pads: their current is not checked; a via is not the net's own "
                                "copper");
    words.cantKnow.emplace_back(
        "a switched or pulsed current heats by its RMS value: the given current should "
        "be that");
    words.cantKnow.emplace_back("the fit's range of width, current and rise has no source yet");
    words.cantKnow.emplace_back(
        "the heat around the track: the ambient and the parts beside it are not known");
    words.sources.push_back(
        {"paper", "Brooks and Adam, Trace Currents and Temperatures Revisited (2015)", "§5, Table 5-1, p. 31",
         "a shorter track ran cooler: 94.7 °C at 6\", 81.5 °C at 2\" (1 oz, 200 mil, 15 A)"});
    return words;
}

} // namespace

const EstimateWords& PowerLoopsWords()
{
    static const EstimateWords words = MakePowerLoopsWords();
    return words;
}

const EstimateWords& ReturnPathWords()
{
    static const EstimateWords words = MakeReturnPathWords();
    return words;
}

const EstimateWords& TooThinWords()
{
    static const EstimateWords words = MakeTooThinWords();
    return words;
}

} // namespace perfboard::analysis
