// End-to-end test of what a DRC finding says about each item it names (B723): its kind, KiCad's own words for
// it, its lock, and for a pour whether its fill waits for a refill. On the multichannel demo board as it
// ships (a GND pour, tracks and vias), copied with one track locked: a full DRC at open, after a part turned
// (the pours' fills stale), and after a refill; the same bytes from two engines. The findings themselves
// (which, how many, their keys and order) are the existing DRC tests' (SessionsTest.cpp's DrcTest, which
// compares the counts with `hello`; the kernel's EditFindingsTest and KeptFindingsJudgeTest): this test adds
// nothing to them and they did not change. B848: a lock through a group and through a part, on a second copy.

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <algorithm>
#include <cstdlib> // mkdtemp
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ErrorInfoOf;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;

constexpr std::string_view k_boardName = "multichannel_mixer-unrouted.kicad_pcb";
// The 19 mm +12V track that runs off the board on F.Cu: KiCad names it in a track_dangling finding.
constexpr std::string_view k_lockedTrackId = "d84e9e2e-a9f6-495b-b465-3d3ddca2739e";
// The part IC3, whose pad 4 an unconnected_items finding names with the GND pour.
constexpr std::string_view k_ic3Id = "e628fff6-80a6-47ed-ab0e-3925977b0887";

// A fresh folder for the board copy, removed with the object.
class TempFolder
{
public:
    TempFolder()
    {
        std::string folder =
            (std::filesystem::temp_directory_path() / "perfboard-e2e-drc-items-XXXXXX").string();
        if (mkdtemp(folder.data()) == nullptr) {
            throw std::runtime_error("no temporary folder");
        }
        m_path = folder;
    }
    ~TempFolder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_path, ignored);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
    TempFolder(TempFolder&&) = delete;
    TempFolder& operator=(TempFolder&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetPathConst() const noexcept { return m_path; }

private:
    std::filesystem::path m_path;
};

// The demo board as it ships, as text.
std::string DemoBoard()
{
    const std::ifstream in(RepoRoot() / "third_party/kicad/demos/multichannel" / k_boardName);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// Where `text` starts in `board`, which must have it.
std::size_t FindIn(const std::string& board, const std::string& text)
{
    const std::size_t at = board.find(text);
    if (at == std::string::npos) {
        throw std::runtime_error("the demo board has no " + text);
    }
    return at;
}

// `board` written into `folder`; returns the copy's path.
std::filesystem::path WriteCopy(const std::filesystem::path& folder, const std::string& board)
{
    const std::filesystem::path copy = folder / k_boardName;
    std::ofstream(copy) << board;
    return copy;
}

// The board as it ships, written into `folder` with the track k_lockedTrackId locked (KiCad reads a
// "(locked yes)" anywhere inside a segment). Returns the copy's path.
std::filesystem::path CopyWithLockedTrack(const std::filesystem::path& folder)
{
    std::string board = DemoBoard();
    board.insert(FindIn(board, "(uuid \"" + std::string(k_lockedTrackId) + "\")"), "(locked yes) ");
    return WriteCopy(folder, board);
}

// B848: the board as it ships, with the track k_lockedTrackId in a new locked group of its own (not locked
// itself) and the part IC3 locked (not its pads). Returns the copy's path.
std::filesystem::path CopyLockedThroughGroupAndPart(const std::filesystem::path& folder)
{
    std::string board = DemoBoard();
    board.insert(
        FindIn(board, "\t(group \"\""),
        "\t(group \"b848\" (uuid \"b8480000-0000-4000-8000-000000000001\") (locked yes) (members \"" +
            std::string(k_lockedTrackId) + "\"))\n");
    board.insert(FindIn(board, "(uuid \"" + std::string(k_ic3Id) + "\")"), "(locked yes) ");
    return WriteCopy(folder, board);
}

template <typename TCall> void ExpectOk(const TCall& call, const std::string_view what)
{
    grpc::ClientContext context;
    const grpc::Status status = call(context);
    const std::optional<pb::ErrorInfo> error = ErrorInfoOf(context);
    EXPECT_TRUE(status.ok()) << what << ": " << (error ? error->code() + " " + error->message() : "");
}

// One open session on `board`.
class Session
{
public:
    Session(pb::EngineService::Stub& stub, const std::filesystem::path& board) : m_stub(&stub)
    {
        pb::OpenSessionRequest request;
        request.set_kicad_project_path(board.string());
        pb::OpenSessionResponse response;
        ExpectOk([&](grpc::ClientContext& context) { return stub.OpenSession(&context, request, &response); },
                 "open");
        m_id = response.session_info().session_id();
    }

    [[nodiscard]] pb::CheckReport FullDrc() const
    {
        pb::RunDrcRequest request;
        request.mutable_branch()->set_session_id(m_id);
        request.set_full(true);
        pb::RunDrcResponse response;
        ExpectOk([&](grpc::ClientContext& context) { return m_stub->RunDrc(&context, request, &response); },
                 "full DRC");
        return response.check_report();
    }

    // Turns `refdes` by 45 degrees: a part moves, so the pours' fills are stale.
    void Turn(const std::string& refdes) const
    {
        pb::Transaction transaction = NewTransaction("test: turn " + refdes);
        pb::Op& op = *transaction.add_ops();
        op.set_op_id("turn");
        op.mutable_rotate()->mutable_item()->set_refdes(refdes);
        op.mutable_rotate()->set_rotation_ddeg(450);
        EXPECT_TRUE(Apply(transaction).committed()) << refdes;
    }

    // Refills every pour, as a revision of its own.
    void Refill() const
    {
        pb::Transaction transaction = NewTransaction("test: refill");
        transaction.mutable_checks()->set_refill_zones(true);
        EXPECT_TRUE(Apply(transaction).has_refill());
    }

private:
    [[nodiscard]] pb::Transaction NewTransaction(const std::string& intent) const
    {
        pb::Transaction transaction;
        transaction.mutable_branch()->set_session_id(m_id);
        transaction.set_intent(intent);
        return transaction;
    }

    [[nodiscard]] pb::ApplyResult Apply(const pb::Transaction& transaction) const
    {
        pb::ApplyRequest request;
        *request.mutable_transaction() = transaction;
        pb::ApplyResponse response;
        ExpectOk([&](grpc::ClientContext& context) { return m_stub->Apply(&context, request, &response); },
                 transaction.intent());
        return response.apply_result();
    }

    pb::EngineService::Stub* m_stub;
    std::string m_id;
};

bool IsZone(const pb::DrcItem& item)
{
    return item.kind() == pb::DrcItem::KIND_ZONE || item.kind() == pb::DrcItem::KIND_TEARDROP;
}

// The first finding of `type` that names the item `uuid`, or null.
const pb::Finding* NamingId(const pb::CheckReport& report, const std::string_view type,
                            const std::string_view uuid)
{
    for (const pb::Finding& finding : report.findings()) {
        if (finding.type() == type && std::ranges::any_of(finding.items(), [&uuid](const pb::ItemRef& item) {
                return item.uuid() == uuid;
            })) {
            return &finding;
        }
    }
    return nullptr;
}

// The first finding of `type` that names a part `refdes` and a pour, or null.
const pb::Finding* NamingPartAndZone(const pb::CheckReport& report, const std::string_view type,
                                     const std::string_view refdes)
{
    for (const pb::Finding& finding : report.findings()) {
        if (finding.type() == type &&
            std::ranges::any_of(finding.items(),
                                [&refdes](const pb::ItemRef& item) { return item.refdes() == refdes; }) &&
            std::ranges::any_of(finding.drc_items(), IsZone)) {
            return &finding;
        }
    }
    return nullptr;
}

// The first finding of `type`, or null.
const pb::Finding* OfType(const pb::CheckReport& report, const std::string_view type)
{
    const auto found = std::ranges::find_if(
        report.findings(), [&type](const pb::Finding& finding) { return finding.type() == type; });
    return found == report.findings().end() ? nullptr : &*found;
}

// Every finding names each of its items' kind and words; a pour says fill_pending exactly when the fills are
// stale, nothing else ever does. Returns how many items are pours.
int ExpectEveryItemDescribed(const pb::CheckReport& report, const bool areFillsStale)
{
    int zones = 0;
    for (const pb::Finding& finding : report.findings()) {
        EXPECT_EQ(finding.drc_items_size(), finding.items_size()) << finding.id();
        for (const pb::DrcItem& item : finding.drc_items()) {
            EXPECT_NE(item.kind(), pb::DrcItem::KIND_UNSPECIFIED) << finding.id();
            EXPECT_FALSE(item.description().empty()) << finding.id();
            EXPECT_EQ(item.fill_pending(), areFillsStale && IsZone(item))
                << finding.id() << " " << item.description();
            zones += IsZone(item) ? 1 : 0;
        }
    }
    return zones;
}

// The checks at open: each kind KiCad names on this board, with its words and the locked track's lock.
void ExpectTheKindsAtOpen(const pb::CheckReport& report)
{
    EXPECT_FALSE(report.pours().stale());
    EXPECT_GT(ExpectEveryItemDescribed(report, /* areFillsStale */ false), 0);

    const pb::Finding* track = NamingId(report, "track_dangling", k_lockedTrackId);
    ASSERT_NE(track, nullptr);
    ASSERT_EQ(track->drc_items_size(), 1);
    EXPECT_EQ(track->drc_items(0).kind(), pb::DrcItem::KIND_TRACK);
    EXPECT_TRUE(track->drc_items(0).locked());
    EXPECT_EQ(track->drc_items(0).description(), "Track [+12V] on F.Cu, length 19.0000 mm");

    const pb::Finding* padAndZone = NamingPartAndZone(report, "unconnected_items", "IC3");
    ASSERT_NE(padAndZone, nullptr);
    for (int i = 0; i < padAndZone->items_size(); ++i) {
        const pb::DrcItem& item = padAndZone->drc_items(i);
        if (padAndZone->items(i).refdes() == "IC3") {
            EXPECT_EQ(item.kind(), pb::DrcItem::KIND_PAD);
            EXPECT_EQ(item.description(), "Pad 4 [GND] of IC3 on B.Cu");
        } else {
            EXPECT_EQ(item.kind(), pb::DrcItem::KIND_ZONE);
            EXPECT_EQ(item.description(), "Zone [GND] on F.Cu and B.Cu, priority 1");
            EXPECT_FALSE(item.locked());
        }
    }

    const pb::Finding* via = OfType(report, "via_dangling");
    ASSERT_NE(via, nullptr);
    EXPECT_EQ(via->drc_items(0).kind(), pb::DrcItem::KIND_VIA);

    const pb::Finding* backText = OfType(report, "nonmirrored_text_on_back_layer");
    ASSERT_NE(backText, nullptr);
    EXPECT_EQ(backText->drc_items(0).kind(), pb::DrcItem::KIND_REFERENCE_TEXT);
    EXPECT_EQ(backText->drc_items(0).description(), "Reference field of R3");

    const pb::Finding* silkEdge = OfType(report, "silk_edge_clearance");
    ASSERT_NE(silkEdge, nullptr);
    ASSERT_EQ(silkEdge->drc_items_size(), 2);
    const bool isEdgeFirst = silkEdge->drc_items(0).kind() == pb::DrcItem::KIND_BOARD_EDGE;
    EXPECT_EQ(silkEdge->drc_items(isEdgeFirst ? 0 : 1).kind(), pb::DrcItem::KIND_BOARD_EDGE);
    EXPECT_EQ(silkEdge->drc_items(isEdgeFirst ? 1 : 0).kind(), pb::DrcItem::KIND_REFERENCE_TEXT);
}

// Every finding as bytes, in the report's order.
std::string FindingBytes(const pb::CheckReport& report)
{
    std::string bytes;
    for (const pb::Finding& finding : report.findings()) {
        bytes += finding.SerializeAsString() + "\n";
    }
    return bytes;
}

// The three full DRCs (at open, after the turn, after the refill) in one engine, checked; their findings as
// bytes.
std::string CheckOneEngine(const std::filesystem::path& board)
{
    EngineProcess engine(board.parent_path());
    const Session session(engine.Stub(), board);
    const pb::CheckReport atOpen = session.FullDrc();
    ExpectTheKindsAtOpen(atOpen);

    session.Turn("R3");
    const pb::CheckReport turned = session.FullDrc();
    EXPECT_TRUE(turned.pours().stale());
    EXPECT_GT(ExpectEveryItemDescribed(turned, /* areFillsStale */ true), 0) << "no finding names a pour";

    session.Refill();
    const pb::CheckReport refilled = session.FullDrc();
    EXPECT_FALSE(refilled.pours().stale());
    EXPECT_GT(ExpectEveryItemDescribed(refilled, /* areFillsStale */ false), 0) << "no finding names a pour";
    return FindingBytes(atOpen) + "--\n" + FindingBytes(turned) + "--\n" + FindingBytes(refilled);
}

TEST(DrcItemsApiTest, EachItemSaysItsKindItsLockAndAPoursPendingFillTheSameInTwoEngines)
{
    const TempFolder folder;
    const std::filesystem::path board = CopyWithLockedTrack(folder.GetPathConst());
    const std::string first = CheckOneEngine(board);
    const std::string second = CheckOneEngine(board);
    EXPECT_EQ(first, second);
}

// B848: KiCad's lock reaches an item through its group, and a pad through its part: both read `locked`, and a
// pour beside them doesn't.
TEST(DrcItemsApiTest, ATrackLockedThroughItsGroupAndAPadThroughItsPartReadLocked)
{
    const TempFolder folder;
    const std::filesystem::path board = CopyLockedThroughGroupAndPart(folder.GetPathConst());
    EngineProcess engine(board.parent_path());
    const Session session(engine.Stub(), board);
    const pb::CheckReport report = session.FullDrc();

    const pb::Finding* track = NamingId(report, "track_dangling", k_lockedTrackId);
    ASSERT_NE(track, nullptr);
    ASSERT_EQ(track->drc_items_size(), 1);
    EXPECT_EQ(track->drc_items(0).kind(), pb::DrcItem::KIND_TRACK);
    EXPECT_TRUE(track->drc_items(0).locked());

    const pb::Finding* padAndZone = NamingPartAndZone(report, "unconnected_items", "IC3");
    ASSERT_NE(padAndZone, nullptr);
    for (int i = 0; i < padAndZone->items_size(); ++i) {
        const pb::DrcItem& item = padAndZone->drc_items(i);
        const bool isIc3 = padAndZone->items(i).refdes() == "IC3";
        EXPECT_EQ(item.kind(), isIc3 ? pb::DrcItem::KIND_PAD : pb::DrcItem::KIND_ZONE) << item.description();
        EXPECT_EQ(item.locked(), isIc3) << item.description();
    }
}

} // namespace
