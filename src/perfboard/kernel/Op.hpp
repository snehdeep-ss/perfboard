// Op: one board operation in a transaction, as plain C++ types that mirror
// proto/perfboard/engine/v2/perfboard_engine.proto (message Op and the placement ops). No protobuf until M3;
// the JSON codec (M2-T10) fills these.
//
// M2 supports four ops: PlaceAt, Rotate, Flip, Lock. Every other op kind of the proto arrives as
// UnsupportedOp, which the planner rejects with UNSUPPORTED_OP (so a caller learns it is not done yet,
// instead of the op being dropped).

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/kicad/BoardEditor.hpp"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::kernel {

// proto ItemRef: how an op names the item it acts on.
struct ItemRef
{
    enum class Kind : std::uint8_t {
        k_Uuid,   // KiCad's item ID, e.g. "3c6a1f0e-..."
        k_Refdes, // "U3"; real boards can repeat one (then the planner asks for the uuid)
        k_Net,    // the next three exist in the proto but no M2 op accepts them
        k_Group,
        k_Region,
    };
    Kind kind = Kind::k_Uuid;
    std::string value;

    bool operator==(const ItemRef&) const = default;
};

// proto Side. k_Unspecified means "keep the current side".
enum class Side : std::uint8_t { k_Unspecified, k_Top, k_Bottom };

// proto Source: where a decision came from (feeds the Evidence Pack).
struct Source
{
    std::string kind; // "datasheet", "app_note", "fab_rule", "calc", "user", "block_library"
    std::string title;
    std::string locator; // "p.12, §2.2.1" or a URL
    std::string quote;

    bool operator==(const Source&) const = default;
};

// Put the footprint's anchor at `position`, at the absolute angle `rotation`, on `side`.
struct PlaceAt
{
    ItemRef item;
    kicad::PointNm position;
    core::Ddeg rotation;
    Side side = Side::k_Unspecified;

    bool operator==(const PlaceAt&) const = default;
};

// Turn the footprint BY `rotation` about its anchor (user decision Q8).
struct Rotate
{
    ItemRef item;
    core::Ddeg rotation;

    bool operator==(const Rotate&) const = default;
};

// Move the footprint to the other side, mirrored left-right about its anchor.
struct Flip
{
    ItemRef item;

    bool operator==(const Flip&) const = default;
};

// Lock or unlock the footprint. A locked footprint can't be placed, turned or flipped.
struct Lock
{
    ItemRef item;
    bool isLocked = true;

    bool operator==(const Lock&) const = default;
};

// Any op kind of the proto that M2 doesn't do yet (PlaceRelative, AddVia, ...).
struct UnsupportedOp
{
    std::string kind; // the proto field name, e.g. "place_relative"

    bool operator==(const UnsupportedOp&) const = default;
};

using OpKind = std::variant<PlaceAt, Rotate, Flip, Lock, UnsupportedOp>;

struct Op
{
    std::string opId; // unique within its transaction, not empty
    std::string rationale;
    std::vector<Source> sources;
    OpKind kind;

    bool operator==(const Op&) const = default;
};

} // namespace perfboard::kernel
