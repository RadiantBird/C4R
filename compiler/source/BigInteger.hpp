#pragma once

#include <compare>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace c4r {

class BigInteger {
public:
    BigInteger(long long value = 0);

    explicit BigInteger(std::string_view text);

    std::string str() const ;

    std::strong_ordering operator<=>(const BigInteger& other) const ;

    bool operator==(const BigInteger& other) const ;

    BigInteger operator-() const ;

    friend BigInteger operator+(const BigInteger& a, const BigInteger& b);

    friend BigInteger operator-(const BigInteger& a, const BigInteger& b);

    friend BigInteger operator*(const BigInteger& a, const BigInteger& b);

    friend BigInteger operator/(const BigInteger& a, const BigInteger& b);

    friend BigInteger operator%(const BigInteger& a, const BigInteger& b);

    static BigInteger power(BigInteger base, BigInteger exponent);

private:
    std::vector<int> digits_{0};
    bool negative_ = false;

    void setMagnitude(unsigned long long value);

    void normalize();

    static int compareMagnitude(const BigInteger& a, const BigInteger& b);

    static BigInteger subtractMagnitude(const BigInteger& a, const BigInteger& b);

    static std::pair<BigInteger, BigInteger> divide(const BigInteger& a, const BigInteger& b);
};

} // namespace c4r
