#include "perfboard/analysis/NetRoles.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <set>

namespace perfboard::analysis {

namespace {

constexpr std::array<std::string_view, 20> k_groundNames{
    "GND",    "AGND", "DGND", "PGND", "SGND",  "CGND", "GNDA",  "GNDD",    "GNDPWR", "GNDREF",
    "GROUND", "VSS",  "VSSA", "VSSD", "VSSIO", "0V",   "EARTH", "CHASSIS", "SHIELD", "SHLD"};
// Typed power pins that are a regulator's switching node or bootstrap, not a supply: not counted as evidence.
constexpr std::array<std::string_view, 5> k_switchPins{"LX", "SW", "PH", "BST", "BOOT"};
// Power names start with one of these (VCC_3V3, VDDIO, VBAT, ...).
constexpr std::array<std::string_view, 19> k_powerPrefixes{
    "VCC",  "VDD",  "VBAT", "VIN",  "VBUS",  "VSYS", "VREG", "VCORE", "VIO", "VREF",
    "AVDD", "DVDD", "AVCC", "DVCC", "IOVDD", "PVDD", "VPP",  "VMOT",  "VLED"};
// A power-looking name with one of these is a signal about the rail: VBAT_SENSE, VBUS_DET, VCC_EN, VPP_ON.
constexpr std::array<std::string_view, 11> k_signalWords{"SENSE", "_EN",  "EN_", "DET", "MON", "ADC",
                                                         "_FB",   "CTRL", "_PG", "_ON", "_OFF"};

std::string Upper(const std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](const char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return out;
}

std::string_view LastPart(const std::string_view name)
{
    const std::size_t slash = name.rfind('/');
    return slash == std::string_view::npos ? name : name.substr(slash + 1);
}

bool Has(const std::string& text, const std::string_view part)
{
    return text.find(part) != std::string::npos;
}

bool IsDigit(const char c)
{
    return c >= '0' && c <= '9';
}

// A voltage written as a name: 3V3, 5V, 12V, 1V8, 3.3V, 5V0.
bool IsVoltageName(const std::string_view name)
{
    std::size_t i = 0;
    while (i < name.size() && (IsDigit(name[i]) || name[i] == '.')) {
        ++i;
    }
    if (i == 0 || i == name.size() || name[i] != 'V' || !IsDigit(name[0])) {
        return false;
    }
    ++i;
    while (i < name.size() && IsDigit(name[i])) {
        ++i;
    }
    return i == name.size();
}

bool IsGroundName(const std::string& name)
{
    return std::ranges::find(k_groundNames, name) != k_groundNames.end() || name.starts_with("GND") ||
           name.ends_with("GND") || name.starts_with("VSS");
}

bool IsPowerName(const std::string& name)
{
    if (name.starts_with('+') || (name.size() > 1 && name[0] == '-' && IsDigit(name[1])) ||
        IsVoltageName(name) || name == "PWR") {
        return true;
    }
    const bool hasPrefix = std::ranges::any_of(
        k_powerPrefixes, [&name](const std::string_view prefix) { return name.starts_with(prefix); });
    const bool hasSignalWord =
        std::ranges::any_of(k_signalWords, [&name](const std::string_view word) { return Has(name, word); });
    return hasPrefix && !hasSignalWord;
}

bool IsTypedPower(const std::string& pinType)
{
    return pinType == "power_in" || pinType == "power_out";
}

// What the net's power_in / power_out pins say, how many there are, and up to three of their names.
struct PinEvidence
{
    std::optional<NetRole> role;
    std::size_t count = 0;
    std::string names;
};

PinEvidence PinsOf(const model::Board& board, const model::NetIndex net)
{
    const model::Design& design = board.GetDesignConst();
    PinEvidence evidence;
    std::size_t grounds = 0;
    std::set<std::string> names;
    for (const std::uint32_t pad : board.GetNetPads(net)) {
        if (!IsTypedPower(design.padPinTypes[pad]) ||
            std::ranges::find(k_switchPins, Upper(design.padPinNames[pad])) != k_switchPins.end()) {
            continue;
        }
        ++evidence.count;
        grounds += RoleFromName(design.padPinNames[pad]) == NetRole::k_Ground ? 1U : 0U;
        names.insert(design.padPinNames[pad]);
    }
    if (evidence.count == 0) {
        return evidence;
    }
    evidence.role = 2 * grounds >= evidence.count ? NetRole::k_Ground : NetRole::k_Power;
    for (const std::string& name : names) {
        if (std::ranges::count(evidence.names, ',') >= 2) {
            evidence.names += ", ...";
            break;
        }
        evidence.names +=
            (evidence.names.empty() ? "" : ", ") + (name.empty() ? std::string("unnamed") : name);
    }
    return evidence;
}

// "1 typed power pin", "2 typed power pins".
std::string PinCount(const std::size_t count)
{
    return std::format("{} typed power pin{}", count, count == 1 ? "" : "s");
}

// What the net's class name says (searched as a whole: "Default,Power" says power).
std::optional<NetRole> ClassRole(const std::string& className)
{
    const std::string name = Upper(className);
    if (Has(name, "GND") || Has(name, "GROUND")) {
        return NetRole::k_Ground;
    }
    if (Has(name, "POWER") || Has(name, "PWR") || Has(name, "SUPPLY")) {
        return NetRole::k_Power;
    }
    return std::nullopt;
}

NetRoleInfo RoleOf(const model::Board& board, const model::NetIndex net)
{
    const model::Design& design = board.GetDesignConst();
    const std::string& name = design.netNames[net.value];
    // A hand-made board may have no net classes.
    const std::string className = design.netClassOfNet.empty()
                                      ? std::string()
                                      : design.netClasses[design.netClassOfNet[net.value]].name;
    const PinEvidence pins = PinsOf(board, net);
    NetRoleInfo info{NetRole::k_Signal, "neither its name, its pins nor its net class says power or ground",
                     pins.role};
    if (const std::optional<NetRole> byName = RoleFromName(name)) {
        info.role = *byName;
        info.reason = std::format("its name, {}, is a {} name", LastPart(name), RoleName(*byName));
        if (pins.role && *pins.role != *byName) {
            info.reason += std::format(" (but {} {} {})", PinCount(pins.count),
                                       pins.count == 1 ? "says" : "say", RoleName(*pins.role));
        }
    } else if (pins.role) {
        info.role = *pins.role;
        info.reason = std::format("{} ({})", PinCount(pins.count), pins.names);
    } else if (const std::optional<NetRole> byClass = ClassRole(className)) {
        info.role = *byClass;
        info.reason = std::format("its net class, {}, is named for {}", className, RoleName(*byClass));
    } else if (design.netHasZone[net.value] != 0) {
        info.role = NetRole::k_Unknown;
        info.reason = "a copper zone is on it, but nothing names its role";
    }
    return info;
}

} // namespace

std::string_view RoleName(const NetRole role) noexcept
{
    switch (role) {
    case NetRole::k_Ground:
        return "ground";
    case NetRole::k_Power:
        return "power";
    case NetRole::k_Signal:
        return "signal";
    case NetRole::k_Unknown:
        break;
    }
    return "unknown";
}

std::optional<NetRole> RoleFromName(const std::string_view name)
{
    const std::string upper = Upper(LastPart(name));
    if (upper.empty()) {
        return std::nullopt;
    }
    if (IsGroundName(upper)) {
        return NetRole::k_Ground;
    }
    if (IsPowerName(upper)) {
        return NetRole::k_Power;
    }
    return std::nullopt;
}

std::vector<NetRoleInfo> FindNetRoles(const model::Board& board)
{
    std::vector<NetRoleInfo> roles;
    roles.reserve(board.NetCount());
    for (std::uint32_t n = 0; n < board.NetCount(); ++n) {
        roles.push_back(RoleOf(board, {n}));
    }
    return roles;
}

} // namespace perfboard::analysis
