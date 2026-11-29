// TidyCanvas: what is already drawn on a block or a page of the readable drawing, and whether a footprint is
// free there (M8b2-T6a-1, T2.9 A5 and A7). Shared by the layout's files, used nowhere else (not API).
//
// A footprint (A7) is points and boxes:
// - points on the grid: a pin's end, its room's lane points (A5), and the points of its wires (a stub, a
//   lane wire kept past a room's end, a rail row's wire);
// - boxes: a symbol's body box, a field's or a title's box, a label's box (reserved in a room), a power
//   symbol's or a PWR_FLAG's box, a sheet symbol's.
// The rules, from A5 and A7 (H1 by T2.5 rule 5; a box holds a point on its edge too):
// - two points at one place clash, but for two of one net where neither is a room's lane point and not both
//   are pin ends (a rule-made wire meets a pin or another wire of its net there: A14);
// - a body box clashes with every point of another part in it; a field, title or sheet symbol box with every
//   point in it; a label box with every point of another net in it but rooms' lane points (a lane point
//   belongs to its own pin's room and to no other); a power symbol's or flag's box with every point of
//   another net in it;
// - two boxes clash when they overlap by H1's test, but a part's body box and the label box of one of its own
//   pins (a label on the pin's end, whose point is that pin's: H1 never counts it).
#pragma once

#include "perfboard/schematic/TidyShapes.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace perfboard::schematic::tidy_detail {

enum class PointKind : std::uint8_t {
    k_PinEnd,
    k_Room, // a lane point of a pin's room (A5)
    k_Wire, // a point of a rule-made wire (a stub, a lane wire past a room, a rail row's wire)
};

struct FootPoint
{
    PointNm atNm;
    std::string net; // an open pin, or one marked no-connect, has a net of its own ("?R1.3")
    PointKind kind = PointKind::k_Wire;
    std::string part;
};

enum class BoxKind : std::uint8_t {
    k_Body,
    k_Text, // a field or a title
    k_Label,
    k_Power, // a power symbol, a PWR_FLAG or a no-connect flag
    k_Sheet,
};

struct FootBox
{
    Box box;
    BoxKind kind = BoxKind::k_Body;
    std::string net;
    std::string part;
};

struct Footprint
{
    std::vector<FootPoint> points;
    std::vector<FootBox> boxes;

    void Append(const Footprint& other);
    // The box round every point and box; nullopt when it is empty.
    [[nodiscard]] std::optional<Box> Bounds() const;
};

class Canvas
{
public:
    // True when every point and box of `footprint`, moved by `offset`, clashes with nothing on the canvas.
    [[nodiscard]] bool IsFree(const Footprint& footprint, PointNm offset) const;
    // Puts the footprint, moved by `offset`, on the canvas (whether or not it is free).
    void Add(const Footprint& footprint, PointNm offset);
    // The box round everything on the canvas; nullopt when it is empty.
    [[nodiscard]] std::optional<Box> Bounds() const { return m_bounds; }

private:
    struct PointRecord
    {
        std::int32_t net = 0;
        std::int32_t part = 0;
        PointKind kind = PointKind::k_Wire;
    };
    struct BoxRecord
    {
        Box box;
        BoxKind kind = BoxKind::k_Body;
        std::int32_t net = 0;
        std::int32_t part = 0;
    };

    [[nodiscard]] std::int32_t FindId(const std::string& name) const;
    [[nodiscard]] std::int32_t Id(const std::string& name);
    [[nodiscard]] bool PointIsFree(const FootPoint& point, PointNm at) const;
    [[nodiscard]] bool BoxIsFree(const FootBox& box, const Box& at) const;
    [[nodiscard]] std::vector<std::int32_t> BoxesNear(const Box& box) const;

    std::map<std::string, std::int32_t> m_ids; // names of nets and parts; 0 is "none"
    std::unordered_map<std::int64_t, std::vector<PointRecord>> m_points; // by grid point
    std::vector<BoxRecord> m_boxes;
    std::unordered_map<std::int64_t, std::vector<std::int32_t>> m_buckets; // box indexes by bucket
    std::optional<Box> m_bounds;
};

} // namespace perfboard::schematic::tidy_detail
