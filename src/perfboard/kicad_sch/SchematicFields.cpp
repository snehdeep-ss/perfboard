// License: GPL-3.0-or-later (links KiCad).
//
// SchematicItems.hpp's field functions: a part's fields on its placed symbol.

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/SchematicItems.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"

#include <algorithm>
#include <font/text_attributes.h>
#include <geometry/eda_angle.h>
#include <map>
#include <sch_field.h>
#include <sch_symbol.h>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kicad_sch::items {

namespace {

wxString Wx(const std::string& text)
{
    return wxString::FromUTF8(text);
}

// The user's own fields of a symbol, by name, with their text.
std::map<std::string, std::string> UserFields(const SCH_SYMBOL& symbol)
{
    std::map<std::string, std::string> fields;
    for (const SCH_FIELD& field : symbol.GetFields()) {
        if (field.GetId() == FIELD_T::USER) {
            fields[ToText(field.GetName())] = ToText(field.GetText());
        }
    }
    return fields;
}

std::map<std::string, std::string> UserFields(const schematic::Part& part)
{
    std::map<std::string, std::string> fields;
    for (const schematic::Field& field : part.fields) {
        fields[field.name] = field.value;
    }
    return fields;
}

// Whether one of KiCad's own fields is shown; false when the symbol has no such field.
bool IsShown(const SCH_SYMBOL& symbol, const FIELD_T id)
{
    const SCH_FIELD* field = symbol.GetField(id);
    return field != nullptr && field->IsVisible();
}

// A field's text, empty when the symbol has no such field.
std::string FieldText(const SCH_SYMBOL& symbol, const FIELD_T id)
{
    const SCH_FIELD* field = symbol.GetField(id);
    return field == nullptr ? std::string() : ToText(field->GetText());
}

const std::vector<std::pair<FIELD_T, std::string schematic::Part::*>>& OwnFields()
{
    static const std::vector<std::pair<FIELD_T, std::string schematic::Part::*>> fields{
        {FIELD_T::VALUE, &schematic::Part::value},
        {FIELD_T::FOOTPRINT, &schematic::Part::footprint},
        {FIELD_T::DATASHEET, &schematic::Part::datasheet},
        {FIELD_T::DESCRIPTION, &schematic::Part::description},
    };
    return fields;
}

// D3: whether the symbol's visible flags differ from the part's marks. Only a part with marks is asked: with
// none, the symbol keeps the flags it has (its library's), as before D3.
bool FlagsDiffer(const SCH_SYMBOL& symbol, const schematic::Part& part)
{
    if (!part.hasShownMarks) {
        return false;
    }
    if (!IsShown(symbol, FIELD_T::REFERENCE) || IsShown(symbol, FIELD_T::VALUE) != part.isValueShown) {
        return true;
    }
    return std::ranges::any_of(part.fields, [&symbol](const schematic::Field& field) {
        const SCH_FIELD* found = symbol.GetField(Wx(field.name));
        return found != nullptr && found->IsVisible() != field.isShown;
    });
}

// The symbol's field a field item names (FindFieldNamed).
SCH_FIELD& FieldNamed(SCH_SYMBOL& symbol, const schematic::DrawnItem& item)
{
    SCH_FIELD* field = FindFieldNamed(symbol, item.pin);
    if (field == nullptr) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "the layout shows a field " + item.owner + " has not: " + item.pin);
    }
    return *field;
}

// T3's measured calls (the plan's "M8b2-T3 notes: the four measurements", point 1): the text centred both
// ways, so its box is centred on the position whatever KiCad's justification flips; the angle turned by a
// quarter on a symbol turned 90 or 270 degrees, since KiCad draws a field's text turned with its symbol then
// (SCH_FIELD::GetDrawRotation, eeschema/sch_field.cpp:537-554); the position a page point (SetPosition undoes
// the symbol's transform itself, sch_field.cpp:1522-1533).
void PlaceField(SCH_FIELD& field, const SCH_SYMBOL& symbol, const schematic::DrawnItem& item)
{
    const bool isSymbolTurned = symbol.GetTransform().y1 != 0;
    field.SetTextAngle(schematic::TextRunsAlongX(item) != isSymbolTurned ? ANGLE_HORIZONTAL : ANGLE_VERTICAL);
    field.SetHorizJustify(GR_TEXT_H_ALIGN_CENTER);
    field.SetVertJustify(GR_TEXT_V_ALIGN_CENTER);
    field.SetPosition(TextCentre(item));
    field.SetVisible(true);
}

} // namespace

SCH_FIELD* FindFieldNamed(SCH_SYMBOL& symbol, const std::string& name)
{
    if (name == "Reference") {
        return symbol.GetField(FIELD_T::REFERENCE);
    }
    if (name == "Value") {
        return symbol.GetField(FIELD_T::VALUE);
    }
    return symbol.GetField(Wx(name));
}

void PlacePartFields(SCH_SYMBOL& symbol, const std::vector<const schematic::DrawnItem*>& fields)
{
    for (SCH_FIELD& field : symbol.GetFields()) {
        field.SetVisible(false);
    }
    for (const schematic::DrawnItem* item : fields) {
        PlaceField(FieldNamed(symbol, *item), symbol, *item);
    }
    symbol.SetFieldsAutoplaced(AUTOPLACE_NONE);
}

void PlaceValueField(SCH_SYMBOL& symbol, const schematic::DrawnItem& field)
{
    PlaceField(*symbol.GetField(FIELD_T::VALUE), symbol, field);
    symbol.SetFieldsAutoplaced(AUTOPLACE_NONE);
}

std::set<std::string> VisibleFieldNames(const SCH_SYMBOL& symbol)
{
    std::set<std::string> names;
    for (const SCH_FIELD& field : symbol.GetFields()) {
        if (field.IsVisible()) {
            names.insert(ToText(field.GetName()));
        }
    }
    return names;
}

bool FieldsDiffer(const SCH_SYMBOL& symbol, const schematic::Part& part)
{
    for (const auto& [id, member] : OwnFields()) {
        if (FieldText(symbol, id) != part.*member) {
            return true;
        }
    }
    return UserFields(symbol) != UserFields(part) || FlagsDiffer(symbol, part);
}

bool SetPartFields(SCH_SYMBOL& symbol, const schematic::Part& part)
{
    if (!FieldsDiffer(symbol, part)) {
        return false;
    }
    for (const auto& [id, member] : OwnFields()) {
        if (FieldText(symbol, id) != part.*member) {
            symbol.GetField(id)->SetText(Wx(part.*member));
        }
    }
    for (const auto& [name, value] : UserFields(symbol)) {
        if (std::ranges::find(part.fields, name, &schematic::Field::name) == part.fields.end()) {
            symbol.RemoveField(Wx(name));
        }
    }
    for (const schematic::Field& wanted : part.fields) {
        SCH_FIELD* field = symbol.GetField(Wx(wanted.name));
        if (field == nullptr) {
            SCH_FIELD added(&symbol, FIELD_T::USER, Wx(wanted.name));
            added.SetVisible(false); // shown below only when the part's marks say so (D3)
            added.SetTextPos(symbol.GetPosition());
            field = symbol.AddField(added);
        }
        field->SetText(Wx(wanted.value));
        if (part.hasShownMarks) {
            field->SetVisible(wanted.isShown);
        }
    }
    // D3: KiCad's own flags from the marks, once a mark was given; with none the library's flags stay.
    if (part.hasShownMarks) {
        symbol.GetField(FIELD_T::REFERENCE)->SetVisible(true);
        symbol.GetField(FIELD_T::VALUE)->SetVisible(part.isValueShown);
    }
    return true;
}

} // namespace perfboard::kicad_sch::items
