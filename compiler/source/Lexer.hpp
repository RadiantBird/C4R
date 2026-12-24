#pragma once

#include "Token.hpp"
#include <cstdint>
#include <string_view>
#include <vector>

namespace c4r {

std::uint32_t decodeCharacter(std::string_view literal);
std::string decodeString(std::string_view literal, TokenType type);

class Lexer {
public:
    explicit Lexer(std::string_view source, std::string sourcePath = {});

    std::vector<Token> tokenize() const;

private:
    std::string source_;
    std::string sourcePath_;
};

} // namespace c4r
