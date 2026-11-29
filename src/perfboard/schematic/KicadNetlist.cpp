#include "perfboard/schematic/KicadNetlist.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/SExpression.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic {

namespace {

using core::EngineException;
using core::ErrorCode;

constexpr std::string_view k_noConnectSuffix = "+no_connect";

// A symbol's pins, by (lib, part).
using LibPins = std::map<std::pair<std::string, std::string>, std::vector<Pin>>;

[[noreturn]] void Fail(const SNode& at, const std::string& what)
{
    throw EngineException(ErrorCode::k_InvalidArgument,
                          std::format("KiCad netlist, line {}: {}", at.line, what));
}

// The child lists of `list` whose head is `head`, in order.
std::vector<const SNode*> ChildrenNamed(const SNode& list, const std::string_view head)
{
    std::vector<const SNode*> found;
    for (const SNode& child : list.children) {
        if (child.GetHead() == head) {
            found.push_back(&child);
        }
    }
    return found;
}

// The first child list of `list` whose head is `head`; null when there is none.
const SNode* FindChildPtrConst(const SNode& list, const std::string_view head)
{
    const auto found =
        std::ranges::find_if(list.children, [&](const SNode& child) { return child.GetHead() == head; });
    return found == list.children.end() ? nullptr : &*found;
}

// The first string or atom after the head of `list`: "x" in (head "x"); empty when there is none.
std::string FirstText(const SNode& list)
{
    for (std::size_t i = 1; i < list.children.size(); ++i) {
        if (!list.children[i].IsList()) {
            return list.children[i].text;
        }
    }
    return {};
}

// The first child list of `list` whose head is `head`; it must be there.
const SNode& RequiredChild(const SNode& list, const std::string_view head)
{
    const SNode* child = FindChildPtrConst(list, head);
    if (child == nullptr) {
        Fail(list, std::format("expected ({} ...) in ({} ...)", head, list.GetHead()));
    }
    return *child;
}

// "x" from the child (head "x") of `list`; empty when there is no such child.
std::string TextOf(const SNode& list, const std::string_view head)
{
    const SNode* child = FindChildPtrConst(list, head);
    return child == nullptr ? std::string() : FirstText(*child);
}

// As TextOf, but the child must be there with a non-empty text.
std::string RequiredText(const SNode& list, const std::string_view head)
{
    std::string text = TextOf(list, head);
    if (text.empty()) {
        Fail(list, std::format("expected ({} \"...\") in ({} ...)", head, list.GetHead()));
    }
    return text;
}

// "/" has no parent; "/a/b/" has "/a/".
std::string ParentPath(const std::string& path)
{
    if (path.size() < 2) {
        return {};
    }
    const std::size_t slash = path.rfind('/', path.size() - 2);
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

PinType ReadPinType(const SNode& at, const std::string& word)
{
    const core::Result<PinType> type = ParsePinType(word);
    if (!type.IsOk()) {
        Fail(at, std::format("unknown pin type \"{}\"", word));
    }
    return type.GetValueConst();
}

LibPins ReadLibParts(const SNode& root)
{
    LibPins libPins;
    const SNode* libparts = FindChildPtrConst(root, "libparts");
    if (libparts == nullptr) {
        return libPins;
    }
    for (const SNode* libpart : ChildrenNamed(*libparts, "libpart")) {
        std::vector<Pin> pins;
        if (const SNode* pinList = FindChildPtrConst(*libpart, "pins")) {
            for (const SNode* pin : ChildrenNamed(*pinList, "pin")) {
                std::string number = RequiredText(*pin, "num");
                if (std::ranges::find(pins, number, &Pin::number) == pins.end()) {
                    pins.push_back(
                        {std::move(number), TextOf(*pin, "name"), ReadPinType(*pin, TextOf(*pin, "type"))});
                }
            }
        }
        const std::string lib = TextOf(*libpart, "lib");
        libPins[{lib, TextOf(*libpart, "part")}] = pins;
        if (const SNode* aliases = FindChildPtrConst(*libpart, "aliases")) {
            for (const SNode* alias : ChildrenNamed(*aliases, "alias")) {
                libPins[{lib, FirstText(*alias)}] = pins;
            }
        }
    }
    return libPins;
}

// The comp's fields as written: its (fields (field (name "N") "V")) when it has them (newer files), else its
// (property (name "N") (value "V")) entries (older files).
std::vector<Field> ReadWrittenFields(const SNode& comp)
{
    std::vector<Field> fields;
    if (const SNode* fieldList = FindChildPtrConst(comp, "fields")) {
        for (const SNode* field : ChildrenNamed(*fieldList, "field")) {
            fields.push_back({TextOf(*field, "name"), FirstText(*field)});
        }
        return fields;
    }
    for (const SNode* property : ChildrenNamed(comp, "property")) {
        fields.push_back({TextOf(*property, "name"), TextOf(*property, "value")});
    }
    return fields;
}

// KiCad's own fields go to the part's members (where the comp's own (value), (footprint), ... left them
// empty); the sheet's fields and KiCad's hidden ki_* fields are dropped; the rest are the user's fields.
void SortOutFields(std::vector<Field> written, Part& part)
{
    const std::array<std::pair<std::string_view, std::string*>, 4> kicadFields = {{
        {"Value", &part.value},
        {"Footprint", &part.footprint},
        {"Datasheet", &part.datasheet},
        {"Description", &part.description},
    }};
    for (Field& field : written) {
        const auto* const own =
            std::ranges::find(kicadFields, field.name, [](const auto& entry) { return entry.first; });
        if (own != kicadFields.end()) {
            if (own->second->empty()) {
                *own->second = std::move(field.value);
            }
        } else if (field.name != "Reference" && field.name != "Sheetname" && field.name != "Sheetfile" &&
                   !field.name.starts_with("ki_")) {
            part.fields.push_back(std::move(field));
        }
    }
}

Part ReadPart(const SNode& comp, const LibPins& libPins)
{
    Part part;
    part.refdes = RequiredText(comp, "ref");
    part.value = TextOf(comp, "value");
    part.footprint = TextOf(comp, "footprint");
    part.datasheet = TextOf(comp, "datasheet");
    part.description = TextOf(comp, "description");
    SortOutFields(ReadWrittenFields(comp), part);
    if (const SNode* libsource = FindChildPtrConst(comp, "libsource")) {
        const std::string lib = TextOf(*libsource, "lib");
        const std::string name = TextOf(*libsource, "part");
        part.libId = lib.empty() ? name : lib + ":" + name;
        if (part.description.empty()) { // older files give it only here
            part.description = TextOf(*libsource, "description");
        }
        const auto pins = libPins.find({lib, name});
        if (pins != libPins.end()) {
            part.pins = pins->second;
        }
    }
    if (const SNode* sheetpath = FindChildPtrConst(comp, "sheetpath")) {
        part.sheet = TextOf(*sheetpath, "names");
    }
    return part;
}

// One (node ...) of a net: its pin, and the pin's type and no-connect mark from its pintype.
struct NetNode
{
    PinRef pin;
    std::string pinFunction;
    PinType type = PinType::k_Unspecified;
    bool hasNoConnectMark = false;
};

// A pin's name from a node's pinfunction. The pinned writer writes "NAME_NUM" (netlist_exporter_xml.cpp, near
// line 1405: the name, "_", the pad number), or just "NUM" for a pin with no name; older files write "NAME".
// So "_NUM" is cut only when NUM is this pin's number. (An older file's pin really named "X_7" on pin 7 would
// lose its "_7": no such file is known.)
std::string PinNameOf(std::string pinFunction, const std::string& number)
{
    const std::string suffix = "_" + number;
    if (pinFunction == number) {
        return {};
    }
    if (pinFunction.size() > suffix.size() && pinFunction.ends_with(suffix)) {
        pinFunction.resize(pinFunction.size() - suffix.size());
    }
    return pinFunction;
}

NetNode ReadNode(const SNode& node)
{
    std::string number = RequiredText(node, "pin");
    std::string name = PinNameOf(TextOf(node, "pinfunction"), number);
    NetNode read{
        {RequiredText(node, "ref"), std::move(number)}, std::move(name), PinType::k_Unspecified, false};
    std::string pinType = TextOf(node, "pintype");
    if (pinType.ends_with(k_noConnectSuffix)) {
        read.hasNoConnectMark = true;
        pinType.resize(pinType.size() - k_noConnectSuffix.size());
    }
    if (!pinType.empty()) {
        read.type = ReadPinType(node, pinType);
    }
    return read;
}

// The nets into `design`, and the pins of nodes their part's libpart lacks into that part.
void ReadNets(const SNode& root, Design& design)
{
    const SNode& nets = RequiredChild(root, "nets");
    std::map<std::string, std::size_t> partOfRefdes;
    for (std::size_t i = 0; i < design.parts.size(); ++i) {
        partOfRefdes.emplace(design.parts[i].refdes, i);
    }
    for (const SNode* net : ChildrenNamed(nets, "net")) {
        std::vector<NetNode> nodes;
        for (const SNode* node : ChildrenNamed(*net, "node")) {
            nodes.push_back(ReadNode(*node));
            const NetNode& read = nodes.back();
            const auto part = partOfRefdes.find(read.pin.refdes);
            if (part != partOfRefdes.end()) {
                std::vector<Pin>& pins = design.parts[part->second].pins;
                if (std::ranges::find(pins, read.pin.pin, &Pin::number) == pins.end()) {
                    pins.push_back({read.pin.pin, read.pinFunction, read.type});
                }
            }
        }
        if (nodes.size() == 1 && nodes.front().hasNoConnectMark) {
            design.noConnectPins.push_back(nodes.front().pin);
            continue;
        }
        Net& kept = design.nets.emplace_back(Net{TextOf(*net, "name"), {}});
        for (NetNode& node : nodes) {
            kept.pins.push_back(std::move(node.pin));
        }
    }
}

Design ReadDesign(const SNode& root)
{
    if (root.GetHead() != "export") {
        Fail(root, std::format("expected (export ...), found ({} ...)", root.GetHead()));
    }
    Design design;
    if (const SNode* header = FindChildPtrConst(root, "design")) {
        for (const SNode* sheet : ChildrenNamed(*header, "sheet")) {
            std::string name = RequiredText(*sheet, "name");
            std::string parent = ParentPath(name);
            design.sheets.push_back({std::move(name), std::move(parent)});
        }
    }
    const LibPins libPins = ReadLibParts(root);
    for (const SNode* comp : ChildrenNamed(RequiredChild(root, "components"), "comp")) {
        design.parts.push_back(ReadPart(*comp, libPins));
    }
    ReadNets(root, design);
    SortDesign(design);
    return design;
}

} // namespace

Design ReadKicadNetlist(const std::string_view text)
{
    SNode root;
    try {
        root = ParseSExpression(text);
    } catch (const EngineException& e) {
        throw EngineException(e.GetCode(), std::string("KiCad netlist, ") + e.what());
    }
    return ReadDesign(root);
}

} // namespace perfboard::schematic
