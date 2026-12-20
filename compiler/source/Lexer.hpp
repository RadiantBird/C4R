#pragma once

#include "Token.hpp"
#include <cstdint>
#include <string_view>
#include <vector>

namespace c4r {

std::uint32_t decodeCharacter(std::string_view literal);

class Lexer {
public:
    explicit Lexer(std::string_view source);

    std::vector<Token> tokenize() const;

private:
    std::string source_;
};

} // namespace c4r
