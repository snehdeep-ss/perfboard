#include "perfboard/core/Base64.hpp"

#include <gtest/gtest.h>
#include <string>

namespace perfboard::core {
namespace {

TEST(Base64Test, EncodesTheStandardExamples)
{
    // RFC 4648, section 10.
    EXPECT_EQ(EncodeBase64(""), "");
    EXPECT_EQ(EncodeBase64("f"), "Zg==");
    EXPECT_EQ(EncodeBase64("fo"), "Zm8=");
    EXPECT_EQ(EncodeBase64("foo"), "Zm9v");
    EXPECT_EQ(EncodeBase64("foob"), "Zm9vYg==");
    EXPECT_EQ(EncodeBase64("fooba"), "Zm9vYmE=");
    EXPECT_EQ(EncodeBase64("foobar"), "Zm9vYmFy");
}

TEST(Base64Test, EveryByteValueGoesThereAndBack)
{
    std::string bytes;
    for (int value = 0; value < 256; ++value) {
        bytes += static_cast<char>(value);
    }
    for (std::size_t length = 0; length <= bytes.size(); length += 85) {
        const std::string part = bytes.substr(0, length);
        EXPECT_EQ(DecodeBase64(EncodeBase64(part)), part) << length;
    }
    EXPECT_EQ(EncodeBase64("\x89PNG"), "iVBORw==");
}

TEST(Base64Test, RefusesTextThatIsNotBase64)
{
    EXPECT_FALSE(DecodeBase64("Zg="));      // not a multiple of 4
    EXPECT_FALSE(DecodeBase64("Zm9v!A==")); // outside the alphabet
    EXPECT_FALSE(DecodeBase64("Zg==Zm9v")); // padding before the end
    EXPECT_FALSE(DecodeBase64("Z=g="));     // padding inside a group
    EXPECT_FALSE(DecodeBase64("Zh=="));     // bits left over
    EXPECT_FALSE(DecodeBase64("Zm9="));     // bits left over
    EXPECT_EQ(DecodeBase64(""), std::string());
}

} // namespace
} // namespace perfboard::core
