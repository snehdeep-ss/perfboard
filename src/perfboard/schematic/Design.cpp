#include "perfboard/schematic/Design.hpp"

#include <algorithm>
#include <iterator>

namespace perfboard::schematic {

std::string PinRef::ToText() const
{
    return refdes + "." + pin;
}

void SortDesign(Design& design)
{
    for (Part& part : design.parts) {
        std::ranges::sort(part.fields);
        std::ranges::sort(part.pins);
    }
    std::ranges::sort(design.parts);
    for (Net& net : design.nets) {
        std::ranges::sort(net.pins);
    }
    std::ranges::sort(design.nets);
    std::ranges::sort(design.sheets);
    std::ranges::sort(design.noConnectPins);
}

std::vector<Field> ShownFieldsOf(const Part& part)
{
    std::vector<Field> shown{{"Reference", part.refdes, true}};
    if (part.isValueShown) {
        shown.push_back({"Value", part.value, true});
    }
    std::vector<Field> own;
    std::ranges::copy_if(part.fields, std::back_inserter(own), &Field::isShown);
    std::ranges::sort(own);
    shown.insert(shown.end(), own.begin(), own.end());
    return shown;
}

bool IsEngineNetName(const std::string_view name) noexcept
{
    return name.starts_with(k_engineNetPrefix);
}

} // namespace perfboard::schematic
