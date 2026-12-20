#pragma once

#include <algorithm>
#include <compare>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace c4r {

// Decimal digits keep source literals and constant expressions independent of
// the host integer width.
class BigInteger {
public:
    BigInteger(long long value = 0) {
        if (value < 0) {
            negative_ = true;
            auto magnitude = static_cast<unsigned long long>(-(value + 1)) + 1;
            setMagnitude(magnitude);
        }
        else {
            setMagnitude(static_cast<unsigned long long>(value));
        }
    }

    explicit BigInteger(std::string_view text) {
        if (text.empty() || text.size() > 4096) {
            throw std::runtime_error("Invalid integer literal");
        }
        digits_.clear();
        if (text.front() == '-') {
            negative_ = true;
            text.remove_prefix(1);
        }
        if (text.empty()) {
            throw std::runtime_error("Invalid integer literal");
        }
        for (auto it = text.rbegin(); it != text.rend(); ++it) {
            if (*it < '0' || *it > '9') {
                throw std::runtime_error("Invalid integer literal");
            }
            digits_.push_back(*it - '0');
        }
        normalize();
    }

    std::string str() const {
        std::string result;
        if (negative_) {
            result = "-";
        }
        for (auto it = digits_.rbegin(); it != digits_.rend(); ++it) {
            result += static_cast<char>('0' + *it);
        }
        return result;
    }

    std::strong_ordering operator<=>(const BigInteger& other) const {
        if (negative_ != other.negative_) {
            if (negative_) {
                return std::strong_ordering::less;
            }
            return std::strong_ordering::greater;
        }
        int order = compareMagnitude(*this, other);
        if (negative_) {
            order = -order;
        }
        return order <=> 0;
    }

    bool operator==(const BigInteger& other) const {
        return (*this <=> other) == 0;
    }

    BigInteger operator-() const {
        BigInteger result = *this;
        if (result != 0) {
            result.negative_ = !result.negative_;
        }
        return result;
    }

    friend BigInteger operator+(const BigInteger& a, const BigInteger& b) {
        if (a.negative_ != b.negative_) {
            if (compareMagnitude(a, b) >= 0) {
                BigInteger result = subtractMagnitude(a, b);
                result.negative_ = a.negative_ && result != 0;
                return result;
            }
            BigInteger result = subtractMagnitude(b, a);
            result.negative_ = b.negative_ && result != 0;
            return result;
        }
        BigInteger result;
        result.digits_.clear();
        int carry = 0;
        for (std::size_t i = 0; i < std::max(a.digits_.size(), b.digits_.size()); ++i) {
            int digit = carry;
            if (i < a.digits_.size()) {
                digit += a.digits_[i];
            }
            if (i < b.digits_.size()) {
                digit += b.digits_[i];
            }
            result.digits_.push_back(digit % 10);
            carry = digit / 10;
        }
        if (carry) {
            result.digits_.push_back(carry);
        }
        result.negative_ = a.negative_;
        result.normalize();
        return result;
    }

    friend BigInteger operator-(const BigInteger& a, const BigInteger& b) {
        return a + -b;
    }

    friend BigInteger operator*(const BigInteger& a, const BigInteger& b) {
        if (a.digits_.size() + b.digits_.size() > 4096) {
            throw std::runtime_error("Constant expression exceeds precision limit");
        }
        BigInteger result;
        result.digits_.assign(a.digits_.size() + b.digits_.size(), 0);
        for (std::size_t i = 0; i < a.digits_.size(); ++i) {
            int carry = 0;
            for (std::size_t j = 0; j < b.digits_.size(); ++j) {
                int digit = result.digits_[i + j] + a.digits_[i] * b.digits_[j] + carry;
                result.digits_[i + j] = digit % 10;
                carry = digit / 10;
            }
            result.digits_[i + b.digits_.size()] += carry;
        }
        result.negative_ = a.negative_ != b.negative_;
        result.normalize();
        return result;
    }

    friend BigInteger operator/(const BigInteger& a, const BigInteger& b) {
        return divide(a, b).first;
    }

    friend BigInteger operator%(const BigInteger& a, const BigInteger& b) {
        return divide(a, b).second;
    }

    static BigInteger power(BigInteger base, BigInteger exponent) {
        if (exponent < 0) {
            throw std::runtime_error("Integer exponent must be nonnegative");
        }
        BigInteger result = 1;
        while (exponent > 0) {
            if (exponent % 2 != 0) {
                result = result * base;
            }
            exponent = exponent / 2;
            if (exponent > 0) {
                base = base * base;
            }
        }
        return result;
    }

private:
    std::vector<int> digits_{0};
    bool negative_ = false;

    void setMagnitude(unsigned long long value) {
        digits_.clear();
        do {
            digits_.push_back(static_cast<int>(value % 10));
            value /= 10;
        } while (value);
    }

    void normalize() {
        while (digits_.size() > 1 && digits_.back() == 0) {
            digits_.pop_back();
        }
        if (digits_.empty()) {
            digits_.push_back(0);
        }
        if (digits_.size() == 1 && digits_[0] == 0) {
            negative_ = false;
        }
    }

    static int compareMagnitude(const BigInteger& a, const BigInteger& b) {
        if (a.digits_.size() != b.digits_.size()) {
            if (a.digits_.size() < b.digits_.size()) {
                return -1;
            }
            return 1;
        }
        for (std::size_t i = a.digits_.size(); i > 0; --i) {
            if (a.digits_[i - 1] != b.digits_[i - 1]) {
                return a.digits_[i - 1] - b.digits_[i - 1];
            }
        }
        return 0;
    }

    static BigInteger subtractMagnitude(const BigInteger& a, const BigInteger& b) {
        BigInteger result;
        result.digits_.clear();
        int borrow = 0;
        for (std::size_t i = 0; i < a.digits_.size(); ++i) {
            int digit = a.digits_[i] - borrow;
            if (i < b.digits_.size()) {
                digit -= b.digits_[i];
            }
            borrow = 0;
            if (digit < 0) {
                digit += 10;
                borrow = 1;
            }
            result.digits_.push_back(digit);
        }
        result.normalize();
        return result;
    }

    static std::pair<BigInteger, BigInteger> divide(const BigInteger& a, const BigInteger& b) {
        if (b == 0) {
            throw std::runtime_error("Division by zero");
        }
        BigInteger quotient;
        quotient.digits_.clear();
        BigInteger remainder;
        BigInteger divisor = b;
        divisor.negative_ = false;
        for (auto it = a.digits_.rbegin(); it != a.digits_.rend(); ++it) {
            remainder = remainder * 10 + *it;
            int digit = 0;
            while (remainder >= divisor) {
                remainder = remainder - divisor;
                ++digit;
            }
            quotient.digits_.insert(quotient.digits_.begin(), digit);
        }
        quotient.negative_ = a.negative_ != b.negative_;
        remainder.negative_ = a.negative_ && remainder != 0;
        quotient.normalize();
        return {quotient, remainder};
    }
};

}
