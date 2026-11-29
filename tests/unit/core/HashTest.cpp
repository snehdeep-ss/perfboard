// Tests for Fnv1a64 (perfboard/core/Hash.hpp), against the published FNV-1a 64-bit test values.

#include "perfboard/core/Hash.hpp"

#include <gtest/gtest.h>
#include <string>

namespace {

using perfboard::core::Fnv1a64;

static_assert(Fnv1a64("") == 0xcbf29ce484222325ULL);
static_assert(Fnv1a64("a") == 0xaf63dc4c8601ec8cULL);
static_assert(Fnv1a64("foobar") == 0x85944171f73967e8ULL);
// Bytes above 0x7F must be hashed as unsigned. Where char is signed, a version that sign-extends
// would give 0x509c41b379fe466e here instead.
static_assert(Fnv1a64("\xff") == 0xaf64724c8602eb6eULL);

TEST(HashTest, SameTextSameHash)
{
    const std::string boardText(100'000, 'x');
    EXPECT_EQ(Fnv1a64(boardText), Fnv1a64(std::string(100'000, 'x')));
}

TEST(HashTest, OneChangedByteChangesTheHash)
{
    std::string text(100'000, 'x');
    const auto before = Fnv1a64(text);
    text[54'321] = 'y';
    EXPECT_NE(Fnv1a64(text), before);
}

TEST(HashTest, BytesAboveSevenBitsAreHashedAsUnsigned)
{
    // Checked at compile time above; repeated at run time on a std::string ("µ" in UTF-8 is 0xC2 0xB5).
    EXPECT_EQ(Fnv1a64(std::string("\xff")), 0xaf64724c8602eb6eULL);
    EXPECT_NE(Fnv1a64(std::string("\xC2\xB5")), Fnv1a64(std::string("\xB5\xC2")));
}

} // namespace
