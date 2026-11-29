// Tests for Quantity and the unit types Nm and Ddeg (perfboard/core/Units.hpp).
//
// Most checks are static_assert: they run inside the compiler, so a broken unit type doesn't
// even build. The TEST cases repeat the arithmetic at run time, on values the compiler can't see.

#include "perfboard/core/Units.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <type_traits>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_ddegPerDegree;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;

static_assert(Nm().GetValue() == 0);
static_assert((Nm(3) + Nm(4)).GetValue() == 7);
static_assert((Nm(3) - Nm(4)).GetValue() == -1);
static_assert((-Nm(5)).GetValue() == -5);
static_assert((Nm(5) * 3).GetValue() == 15);
static_assert((3 * Nm(5)).GetValue() == 15);
static_assert(Nm(1) < Nm(2) && Nm(2) == Nm(2) && Nm(3) >= Nm(2));
static_assert(Nm(250 * k_nmPerMm).GetValue() == 250'000'000); // a 250 mm board edge
static_assert([] {
    Nm lengthNm(10);
    lengthNm += Nm(5);
    lengthNm -= Nm(2);
    return lengthNm == Nm(13);
}());
static_assert(Ddeg(900) + Ddeg(900) == Ddeg(1800)); // 90° + 90° = 180°
static_assert((-Ddeg(450) * 2).GetValue() == -900);
static_assert(Ddeg(90 * k_ddegPerDegree).GetValue() == 900);

// Large boards need more than 32 bits of nanometres once you add up lengths.
static_assert(std::is_same_v<Nm::Rep, std::int64_t>);
static_assert(std::is_same_v<Ddeg::Rep, std::int32_t>);

// Units are as cheap as the integer inside (fit for flat arrays in solvers).
static_assert(sizeof(Nm) == sizeof(std::int64_t));
static_assert(std::is_trivially_copyable_v<Nm>);

// The whole point: no silent unit mix-ups and no silent int -> unit conversion.
static_assert(!std::is_convertible_v<std::int64_t, Nm>);
static_assert(!std::is_convertible_v<Nm, std::int64_t>);
static_assert(!std::is_convertible_v<Ddeg, Nm>);
template <typename TLeft, typename TRight>
concept CanAdd = requires(TLeft left, TRight right) { left + right; };
static_assert(CanAdd<Nm, Nm>);
static_assert(!CanAdd<Nm, Ddeg>);
static_assert(!CanAdd<Nm, std::int64_t>);

// A value the compiler can't fold at compile time.
template <typename T> T Opaque(const T value)
{
    volatile T copy = value;
    return copy;
}

TEST(UnitsTest, NmArithmeticAtRunTime)
{
    const Nm widthNm(Opaque<std::int64_t>(150'000)); // a 0.15 mm track
    const Nm gapNm(Opaque<std::int64_t>(100'000));
    EXPECT_EQ((widthNm + gapNm).GetValue(), 250'000);
    EXPECT_EQ((widthNm - gapNm).GetValue(), 50'000);
    EXPECT_EQ((widthNm * 4).GetValue(), 600'000);
    EXPECT_LT(gapNm, widthNm);
}

TEST(UnitsTest, NmHoldsLengthsBeyond32Bits)
{
    // 3 m of track in total: more than a 32-bit int can hold in nanometres.
    const Nm totalNm = Nm(Opaque<std::int64_t>(1'000 * k_nmPerMm)) * 3;
    EXPECT_EQ(totalNm.GetValue(), 3'000'000'000);
}

TEST(UnitsTest, DdegArithmeticAtRunTime)
{
    Ddeg rotationDdeg(Opaque<std::int32_t>(2'700)); // 270°
    rotationDdeg += Ddeg(900);
    EXPECT_EQ(rotationDdeg.GetValue(), 3'600);
}

} // namespace
