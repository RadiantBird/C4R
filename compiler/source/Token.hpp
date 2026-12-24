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
    String,
    CString,
    FormatString,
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
    std::string sourcePath;
};

} // namespace c4r
