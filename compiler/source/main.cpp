#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

enum NodeType {

};

struct ASTNode {

};

enum TokenType {
    Keyword,
    Identifier,
    Integer,
    Operator,
    Punctuation,
    EndOfFile
};

struct Token {
    TokenType type;
    std::string text;
    std::size_t line;
    std::size_t column;
};

class PreProcessor {

};

class Lexer {
public:
    explicit Lexer(std::string_view source) : source_(source) {}

    std::vector<Token> tokenize() const {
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
        constexpr std::array<std::string_view, 9> keywords = {
            "int", "mut", "const", "static", "auto", "var", "let", "function", "return"
        };
        while (pos < source_.size()) {
            char c = source_[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') {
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
            else if (is_digit(c)) {
                do { advance(); } while (pos < source_.size() && is_digit(source_[pos]));
                type = Integer;
            }
            else if (std::string_view("=+-*/").find(c) != std::string_view::npos) {
                advance();
                if (c == '=' && pos < source_.size() && source_[pos] == '=') advance();
                type = Operator;
            }
            else if (std::string_view("(){},;").find(c) != std::string_view::npos) {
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

private:
    std::string source_;
};

class Parser {

};

int main() {
    try {
        const Lexer lexer("int x = 1 + 2 * 3;");
        constexpr std::array names = {"Keyword", "Identifier", "Integer", "Operator", "Punctuation", "EndOfFile"};
        for (const Token& token : lexer.tokenize()) {
            std::cout << token.line << ':' << token.column << ' ' << names[token.type] << " '" << token.text << "'\n";
        }
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
