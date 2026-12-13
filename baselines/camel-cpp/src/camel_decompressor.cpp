#include "camel/camel_decompressor.hpp"

#include <cmath>

#include "camel/java_compat.hpp"

namespace camel {

namespace {

constexpr std::int64_t kPowers[] = {1LL, 10LL, 100LL, 1000LL, 10000LL};
constexpr int kMValueBits[] = {3, 5, 7, 10, 15};

}  // namespace

std::vector<double> CamelDecompressor::decompress(std::size_t count) {
    std::vector<double> values;
    values.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (i == 0) {
            const double firstVal = jcompat::longBitsToDouble(in_.readLong(64));
            storedVal_ = jcompat::d2i(firstVal);
            values.push_back(firstVal);
        } else {
            values.push_back(nextValue());
        }
    }
    return values;
}

double CamelDecompressor::nextValue() {
    // ---- integer part ----
    const int intSignal = in_.readInt(1);
    const int integerNum = in_.readInt(2);
    std::int64_t diffVal;
    if (integerNum < 3) {
        diffVal = integerNum - 1;
    } else {
        const int diffSymbol = in_.readBit();  // 0 = negative, 1 = positive
        const int range = in_.readInt(1);
        diffVal = (range == 0) ? in_.readInt(3) : in_.readInt(16);
        diffVal = (diffSymbol == 0 ? -1 : 1) * diffVal;
    }
    storedVal_ += diffVal;

    int intNonNegative = (storedVal_ >= 0) ? 1 : 0;
    if (storedVal_ == 0 && intSignal == 0) intNonNegative = 0;  // -0.x
    const std::int64_t intAbs = storedVal_ < 0 ? -storedVal_ : storedVal_;

    // ---- decimal part ----
    const int decimalCount = in_.readInt(2) + 1;
    const int isM = in_.readInt(1);
    std::uint64_t xorBits = 0;
    if (isM == 1) {
        xorBits = in_.readLong(decimalCount) << (52 - decimalCount);
    }

    int mInt;
    if (decimalCount <= 1) {
        mInt = in_.readInt(3);
    } else if (decimalCount == 2) {
        mInt = (in_.readInt(1) == 0) ? in_.readInt(3) : in_.readInt(5);
    } else if (decimalCount == 3) {
        const int t = in_.readInt(2);
        if (t == 0) mInt = in_.readInt(1);
        else if (t == 1) mInt = in_.readInt(3);
        else if (t == 2) mInt = in_.readInt(5);
        else mInt = in_.readInt(kMValueBits[decimalCount - 1]);
    } else {
        const int t = in_.readInt(2);
        if (t == 0) mInt = in_.readInt(4);
        else if (t == 1) mInt = in_.readInt(6);
        else if (t == 2) mInt = in_.readInt(8);
        else mInt = in_.readInt(kMValueBits[decimalCount - 1]);
    }

    const double scale = static_cast<double>(kPowers[decimalCount]);
    double decimalVal;
    if (isM == 1) {
        const double m = static_cast<double>(mInt) / scale + 1;
        const std::uint64_t decimalLong = xorBits ^ jcompat::doubleToLongBits(m);
        decimalVal = jcompat::longBitsToDouble(decimalLong) - 1;
    } else {
        decimalVal = static_cast<double>(mInt) / static_cast<double>(kPowers[decimalCount]);
    }
    decimalVal = static_cast<double>(jcompat::round(decimalVal * scale)) / scale;

    // Same floating-point expression order as the Java code.
    const double pw = static_cast<double>(kPowers[decimalCount]);
    const double combined =
        (static_cast<double>(intAbs * kPowers[decimalCount]) + decimalVal * pw) / pw;
    return (intNonNegative == 0 ? -1.0 : 1.0) * combined;
}

}  // namespace camel
