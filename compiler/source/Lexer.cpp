#include "Lexer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace c4r {

std::uint32_t decodeCharacter(std::string_view literal) {
std::string_view text = literal.substr(1, literal.size() - 2);
if (text.empty()) {
    throw std::runtime_error("Empty character literal");
}
std::uint32_t value = 0;
std::size_t consumed = 0;
if (text[0] == '\\') {
    if (text.size() < 2) {
        throw std::runtime_error("Invalid character escape");
    }
    consumed = 2;
    switch (text[1]) {
    case '\\': value = '\\'; break;
    case '\'': value = '\''; break;
    case '"': value = '"'; break;
    case '0': value = 0; break;
    case 'n': value = '\n'; break;
    case 'r': value = '\r'; break;
    case 't': value = '\t'; break;
    case 'a': value = '\a'; break;
    case 'b': value = '\b'; break;
    case 'f': value = '\f'; break;
    case 'v': value = '\v'; break;
    case 'x':
    case 'u':
    case 'U': {
        std::size_t digits = 2;
        if (text[1] == 'u') { digits = 4; }
        else if (text[1] == 'U') { digits = 8; }
        if (text.size() != digits + 2) {
            throw std::runtime_error("Invalid hexadecimal character escape");
        }
        auto parsed = std::from_chars(text.data() + 2, text.data() + text.size(), value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
            throw std::runtime_error("Invalid hexadecimal character escape");
        }
        consumed = text.size();
        break;
    }
    default: throw std::runtime_error("Unknown character escape");
    }
}
else {
    auto first = static_cast<unsigned char>(text[0]);
    std::uint32_t minimum = 0;
    if (first < 0x80) {
        value = first;
        consumed = 1;
    }
    else if (first >= 0xC2 && first <= 0xDF) {
        value = first & 0x1F;
        consumed = 2;
        minimum = 0x80;
    }
    else if (first >= 0xE0 && first <= 0xEF) {
        value = first & 0x0F;
        consumed = 3;
        minimum = 0x800;
    }
    else if (first >= 0xF0 && first <= 0xF4) {
        value = first & 0x07;
        consumed = 4;
        minimum = 0x10000;
    }
    else {
        throw std::runtime_error("Invalid UTF-8 character");
    }
    if (text.size() < consumed) {
        throw std::runtime_error("Invalid UTF-8 character");
    }
    for (std::size_t i = 1; i < consumed; ++i) {
        auto next = static_cast<unsigned char>(text[i]);
        if ((next & 0xC0) != 0x80) {
            throw std::runtime_error("Invalid UTF-8 character");
        }
        value = (value << 6) | (next & 0x3F);
    }
    if (value < minimum) {
        throw std::runtime_error("Invalid UTF-8 character");
    }
}
if (consumed != text.size() || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
    throw std::runtime_error("Character literal must contain one Unicode code point");
}
return value;
}

Lexer::Lexer(std::string_view source) : source_(source) {}

std::vector<Token> Lexer::tokenize() const {
    std::vector<Token> tokens;
    std::size_t pos = 0, line = 1, column = 1;
    const auto advance = [&]() {
        if (source_[pos] == '\r' && pos + 1 < source_.size() && source_[pos + 1] == '\n') {
            pos += 2;
            ++line;
            column = 1;
        }
        else if (source_[pos] == '\n' || source_[pos] == '\r') {
            ++pos;
            ++line;
            column = 1;
        }
        else {
            ++pos;
            ++column;
        }
    };
    const auto is_letter = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
    constexpr std::array<std::string_view, 27> keywords = {
        "bool", "true", "false", "int", "void", "mut", "const", "static",
        "auto", "var", "let", "function", "return", "if", "else", "while",
        "capture", "namespace", "class", "struct", "enum", "public", "private", "friend", "foe", "nullptr", "ack"
    };
    const auto is_whitespace = [](char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
    };

    while (pos < source_.size()) {
        char c = source_[pos];
        if (is_whitespace(c)) {
            advance();
            continue;
        }
        const std::size_t start = pos, start_line = line, start_column = column;
        if (c == '/' && pos + 1 < source_.size() && source_[pos + 1] == '/') {
            advance(); advance();
            while (pos < source_.size() && source_[pos] != '\n' && source_[pos] != '\r') advance();
            continue;
        }
        if (c == '/' && pos + 1 < source_.size() && source_[pos + 1] == '*') {
            advance(); advance();
            while (pos < source_.size() && !(source_[pos] == '*' && pos + 1 < source_.size() && source_[pos + 1] == '/')) advance();
            if (pos == source_.size()) {
                throw std::runtime_error("Unterminated block comment at " + std::to_string(start_line) + ":" + std::to_string(start_column));
            }
            advance(); advance();
            continue;
        }
        TokenType type;
        if (is_letter(c)) {
            do { advance(); } while (pos < source_.size() && (is_letter(source_[pos]) || is_digit(source_[pos])));
            std::string_view word(source_.data() + start, pos - start);
            type = std::find(keywords.begin(), keywords.end(), word) != keywords.end() ? Keyword : Identifier;
        }
        else if (c == '\'') {
            advance();
            while (pos < source_.size() && source_[pos] != '\'' && source_[pos] != '\n' && source_[pos] != '\r') {
                if (source_[pos] == '\\') {
                    advance();
                    if (pos == source_.size() || source_[pos] == '\n' || source_[pos] == '\r') {
                        break;
                    }
                }
                advance();
            }
            if (pos == source_.size() || source_[pos] != '\'') {
                throw std::runtime_error("Unterminated character literal at " + std::to_string(start_line) + ":" + std::to_string(start_column));
            }
            advance();
            type = Character;
        }
        else if (is_digit(c)) {
            if (c == '0' && pos + 1 < source_.size() && (source_[pos + 1] == 'x' || source_[pos + 1] == 'X')) {
                advance();
                advance();
                std::size_t digits = pos;
                while (pos < source_.size() && ((source_[pos] >= '0' && source_[pos] <= '9') ||
                       (source_[pos] >= 'a' && source_[pos] <= 'f') || (source_[pos] >= 'A' && source_[pos] <= 'F'))) {
                    advance();
                }
                if (digits == pos) {
                    throw std::runtime_error("Invalid hexadecimal literal");
                }
                type = Integer;
                tokens.push_back({type, source_.substr(start, pos - start), start_line, start_column});
                continue;
            }
            do { advance(); } while (pos < source_.size() && is_digit(source_[pos]));
            type = Integer;
            if (pos < source_.size() && source_[pos] == '.') {
                type = Floating;
                advance();
                while (pos < source_.size() && is_digit(source_[pos])) {
                    advance();
                }
            }
            if (pos < source_.size() && (source_[pos] == 'e' || source_[pos] == 'E')) {
                type = Floating;
                advance();
                if (pos < source_.size() && (source_[pos] == '+' || source_[pos] == '-')) {
                    advance();
                }
                if (pos == source_.size() || !is_digit(source_[pos])) {
                    throw std::runtime_error("Invalid floating literal");
                }
                while (pos < source_.size() && is_digit(source_[pos])) {
                    advance();
                }
            }
        }
        else if (source_.compare(pos, 2, "::") == 0) {
            advance();
            advance();
            type = ScopeResolution;
        }
        else if (source_.compare(pos, 2, "&&") == 0 || source_.compare(pos, 2, "->") == 0) {
            advance();
            advance();
            type = Operator;
        }
        else if (std::string_view("=+-*/%!<>~`&").find(c) != std::string_view::npos) {
            advance();
            if (pos < source_.size() && source_[pos] == '=') {
                advance();
            }
            else if (c == '!') {
                throw std::runtime_error("Unexpected '!' at " + std::to_string(start_line) + ":" + std::to_string(start_column));
            }
            type = Operator;
        }
        else if (std::string_view("()[]{},;.:").find(c) != std::string_view::npos) {
            advance();
            type = Punctuation;
        }
        else {
            throw std::runtime_error("Unexpected character '" + std::string(1, c) + "' at " + std::to_string(start_line) + ":" + std::to_string(start_column));
        }
        tokens.push_back({type, source_.substr(start, pos - start), start_line, start_column});
    }
    tokens.push_back({EndOfFile, "", line, column});
    return tokens;
}

} // namespace c4r
