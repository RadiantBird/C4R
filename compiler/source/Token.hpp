#pragma once

#include <cstddef>
#include <string>

namespace c4r {

enum TokenType {
    Keyword,
    Identifier,
    Integer,
    Floating,
    Character,
    Operator,
    Punctuation,
    ScopeResolution,
    EndOfFile
};

struct Token {
    TokenType type;
    std::string text;
    std::size_t line;
    std::size_t column;
};

} // namespace c4r
