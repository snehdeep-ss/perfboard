#include "perfboard/schematic/Digest.hpp"

#include "perfboard/core/Hash.hpp"

#include <array>
#include <bit>
#include <string>
#include <vector>

namespace perfboard::schematic {

namespace {

// FNV-1a over a sequence of fields, each with its length, so ("ab", "c") and ("a", "bc") differ. Numbers go
// in as 8 bytes in the machine's order (little-endian on everything we build for), as model/Digest.cpp does.
class Hasher
{
public:
    void Add(const std::int64_t value) noexcept
    {
        for (const char byte : std::bit_cast<std::array<char, sizeof(value)>>(value)) {
            m_hash = core::Fnv1a64Step(m_hash, static_cast<std::uint8_t>(byte));
        }
    }
    void Add(const std::string& text) noexcept
    {
        Add(static_cast<std::int64_t>(text.size()));
        for (const char byte : text) {
            m_hash = core::Fnv1a64Step(m_hash, static_cast<std::uint8_t>(byte));
        }
    }
    void Add(const PinRef& pin) noexcept
    {
        Add(pin.refdes);
        Add(pin.pin);
    }
    void Add(const Pin& pin) noexcept
    {
        Add(pin.number);
        Add(pin.name);
        Add(static_cast<std::int64_t>(pin.type));
    }
    void Add(const Field& field) noexcept
    {
        Add(field.name);
        Add(field.value);
    }
    void Add(const Part& part) noexcept
    {
        Add(part.refdes);
        Add(part.libId);
        Add(part.value);
        Add(part.footprint);
        Add(part.datasheet);
        Add(part.description);
        Add(part.sheet);
        Add(part.fields);
        Add(part.pins);
        // D3: the shown marks only for a part that has some, so a design with none keeps the digest it had
        // before D3 (saved journals and pinned digests stay true).
        if (part.hasShownMarks) {
            Add(std::string("shown"));
            Add(static_cast<std::int64_t>(part.isValueShown));
            for (const Field& field : part.fields) {
                Add(static_cast<std::int64_t>(field.isShown));
            }
        }
    }
    void Add(const Net& net) noexcept
    {
        Add(net.name);
        Add(net.pins);
    }
    void Add(const Sheet& sheet) noexcept
    {
        Add(sheet.name);
        Add(sheet.parent);
    }
    template <typename T> void Add(const std::vector<T>& values) noexcept
    {
        Add(static_cast<std::int64_t>(values.size()));
        for (const T& value : values) {
            Add(value);
        }
    }

    [[nodiscard]] std::uint64_t GetHash() const noexcept { return m_hash; }

private:
    std::uint64_t m_hash = core::k_fnvOffsetBasis;
};

} // namespace

std::uint64_t Digest(const Design& design)
{
    Design sorted = design;
    SortDesign(sorted);
    Hasher hasher;
    hasher.Add(sorted.parts);
    hasher.Add(sorted.nets);
    hasher.Add(sorted.sheets);
    hasher.Add(sorted.noConnectPins);
    return hasher.GetHash();
}

} // namespace perfboard::schematic
