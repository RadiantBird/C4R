#include <algorithm>
#include <array>
#include <charconv>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#define NOMINMAX
#include <windows.h>
#include "BigInteger.h"

namespace c4r {

enum TokenType {
    Keyword,
    Identifier,
    Integer,
    Floating,
    Character,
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

static std::uint32_t decodeCharacter(std::string_view literal) {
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
        constexpr std::array<std::string_view, 17> keywords = {
            "bool", "true", "false", "int", "void", "mut", "const", "static",
            "auto", "var", "let", "function", "return", "if", "else", "while",
            "capture"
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
            else if (source_.compare(pos, 2, "&&") == 0) {
                advance();
                advance();
                type = Operator;
            }
            else if (std::string_view("=+-*/%!<>`").find(c) != std::string_view::npos) {
                advance();
                if (pos < source_.size() && source_[pos] == '=') {
                    advance();
                }
                else if (c == '!') {
                    throw std::runtime_error("Unexpected '!' at " + std::to_string(start_line) + ":" + std::to_string(start_column));
                }
                type = Operator;
            }
            else if (std::string_view("()[]{},;").find(c) != std::string_view::npos) {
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

enum class NodeType {
    Program,
    FunctionDefinition,
    FunctionExpression,
    FunctionCall,
    Parameter,
    CaptureDeclaration,
    ExpressionStatement,
    VariableDeclaration,
    Assignment,
    ArrayInitializer,
    Index,
    WhileStatement,
    Block,
    IfStatement,
    IfExpression,
    Return,
    UnaryExpression,
    ChainedComparison,
    BinaryExpression,
    IntegerLiteral,
    FloatingLiteral,
    CharacterLiteral,
    BooleanLiteral,
    Identifier
};

enum class ScalarKind {
    Int32, Int = Int32, Int8, Int16, Int64, UInt8, UInt16, UInt32, UInt64, Float, Double, Bool, UniChar, Void, Array, Function
};

struct TypeInfo;

struct ScalarType {
    ScalarKind kind;
    std::string_view name;
    std::string_view llvm;
    unsigned bits;
    bool isSigned;
    bool isFloating;
};

class TypeHandler {
public:
    static std::string identity(const TypeInfo& type);
    static bool equal(const TypeInfo& left, const TypeInfo& right) {
        return identity(left) == identity(right);
    }

    static const ScalarType& get(ScalarKind kind) {
        for (const auto& type : types_) {
            if (type.kind == kind) {
                return type;
            }
        }
        throw std::logic_error("Unknown scalar type");
    }

    static std::optional<ScalarKind> find(std::string_view name) {
        for (const auto& alias : aliases_) {
            if (alias.first == name) {
                return alias.second;
            }
        }
        for (const auto& type : types_) {
            if (type.name == name) {
                return type.kind;
            }
        }
        return std::nullopt;
    }

    static bool integer(ScalarKind kind) {
        if (kind == ScalarKind::Array || kind == ScalarKind::Function) {
            return false;
        }
        const auto& type = get(kind);
        return type.bits > 1 && !type.isFloating && kind != ScalarKind::UniChar;
    }

    static bool floating(ScalarKind kind) {
        return kind == ScalarKind::Float || kind == ScalarKind::Double;
    }

    static bool fits(ScalarKind kind, const BigInteger& value) {
        const auto& type = get(kind);
        BigInteger limit = BigInteger::power(2, type.bits);
        if (type.isSigned) {
            limit = limit / 2;
            return value >= -limit && value < limit;
        }
        return value >= 0 && value < limit;
    }

private:
    static constexpr std::array<std::pair<std::string_view, ScalarKind>, 18> aliases_ = {{
        {"char", ScalarKind::Int8}, {"i8", ScalarKind::Int8},
        {"short", ScalarKind::Int16}, {"i16", ScalarKind::Int16},
        {"int", ScalarKind::Int32}, {"i32", ScalarKind::Int32},
        {"long", ScalarKind::Int64}, {"i64", ScalarKind::Int64},
        {"unsigned char", ScalarKind::UInt8}, {"u8", ScalarKind::UInt8},
        {"unsigned short", ScalarKind::UInt16}, {"u16", ScalarKind::UInt16},
        {"unsigned int", ScalarKind::UInt32}, {"u32", ScalarKind::UInt32},
        {"unsigned long", ScalarKind::UInt64}, {"u64", ScalarKind::UInt64}
    }};
    static constexpr std::array<ScalarType, 13> types_ = {{
        {ScalarKind::Int32, "int32", "i32", 32, true, false},
        {ScalarKind::Int8, "int8", "i8", 8, true, false},
        {ScalarKind::Int16, "int16", "i16", 16, true, false},
        {ScalarKind::Int64, "int64", "i64", 64, true, false},
        {ScalarKind::UInt8, "uint8", "i8", 8, false, false},
        {ScalarKind::UInt16, "uint16", "i16", 16, false, false},
        {ScalarKind::UInt32, "uint32", "i32", 32, false, false},
        {ScalarKind::UInt64, "uint64", "i64", 64, false, false},
        {ScalarKind::Float, "float", "float", 32, true, true},
        {ScalarKind::Double, "double", "double", 64, true, true},
        {ScalarKind::Bool, "bool", "i1", 1, false, false},
        {ScalarKind::UniChar, "unichar", "i32", 32, false, false},
        {ScalarKind::Void, "void", "void", 0, false, false}
    }};
};

struct TypeInfo {
    std::shared_ptr<TypeInfo> element;
    std::size_t length = 0;
    bool isVoid = false;
    bool isFunction = false;
    bool isBool = false;
    bool inferred = false;
    ScalarKind scalar = ScalarKind::Int32;
    std::string parameterName;
};

std::string TypeHandler::identity(const TypeInfo& type) {
    if (type.element) {
        return "Array<" + identity(*type.element) + "," + std::to_string(type.length) + ">";
    }
    if (!type.parameterName.empty()) {
        return type.parameterName;
    }
    if (type.isVoid) {
        return "void";
    }
    if (type.isBool) {
        return "bool";
    }
    return std::string(get(type.scalar).name);
}

struct ASTNode {
    NodeType type;
    Token token;
    std::vector<std::unique_ptr<ASTNode>> children;
    std::vector<Token> operators;
    bool mutableVariable = false;
    bool constantVariable = false;
    std::shared_ptr<TypeInfo> declaredType;
    std::vector<Token> typeParameters;
    std::vector<std::shared_ptr<TypeInfo>> typeArguments;
};

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {
        if (tokens_.empty() || tokens_.back().type != EndOfFile) {
            throw std::invalid_argument("Token stream must end with EOF");
        }
    }

    std::unique_ptr<ASTNode> parse() {
        auto program = makeNode(NodeType::Program, current());
        while (current().type != EndOfFile) {
            program->children.push_back(parseStatement());
        }
        return program;
    }

private:
    std::vector<Token> tokens_;
    std::vector<std::string> typeNames_;
    std::size_t position_ = 0;

    const Token& current() const { return tokens_[position_]; }

    static std::unique_ptr<ASTNode> makeNode(NodeType type, const Token& token) {
        return std::make_unique<ASTNode>(type, token, std::vector<std::unique_ptr<ASTNode>>{}, std::vector<Token>{});
    }

    [[noreturn]] void error(const std::string& message) const {
        throw std::runtime_error(message + " at " + std::to_string(current().line) + ":" + std::to_string(current().column));
    }

    Token consume(TokenType type, std::string_view text, const std::string& message) {
        if (current().type != type || (!text.empty() && current().text != text)) {
            error(message);
        }
        return tokens_[position_++];
    }

    std::unique_ptr<ASTNode> parseStatement() {
        if (current().type == Keyword && current().text == "capture") {
            auto node = makeNode(NodeType::CaptureDeclaration, tokens_[position_++]);
            for (;;) {
                node->operators.push_back(consume(Identifier, "", "Expected capture name"));
                if (current().text != ",") {
                    break;
                }
                ++position_;
            }
            consume(Punctuation, ";", "Expected ';'");
            return node;
        }
        if (current().type == Keyword && current().text == "while") {
            auto node = makeNode(NodeType::WhileStatement, tokens_[position_++]);
            consume(Punctuation, "(", "Expected '('");
            node->children.push_back(parseExpression());
            consume(Punctuation, ")", "Expected ')'");
            node->children.push_back(parseBlock());
            return node;
        }
        if (current().type == Keyword && current().text == "if") {
            return parseIf(false);
        }
        if (current().type == Keyword && current().text == "return") {
            auto node = makeNode(NodeType::Return, tokens_[position_++]);
            if (current().text != ";") {
                node->children.push_back(parseExpression());
            }
            consume(Punctuation, ";", "Expected ';'");
            return node;
        }
        if (current().type == Punctuation && current().text == "{") {
            return parseBlock();
        }
        if (current().type == Identifier && current().text != "Array" && current().text != "unsigned" && tokens_[position_ + 1].type != Identifier) {
            std::size_t start = position_;
            Token name = tokens_[position_++];
            auto target = parseIndexes(parseCall(makeNode(NodeType::Identifier, name)));
            if (current().type != Operator || (current().text != "=" && current().text != "+=" &&
                current().text != "-=" && current().text != "*=" && current().text != "/=" && current().text != "%=")) {
                position_ = start;
                auto node = makeNode(NodeType::ExpressionStatement, name);
                node->children.push_back(parseExpression());
                consume(Punctuation, ";", "Expected ';'");
                return node;
            }
            auto node = makeNode(NodeType::Assignment, name);
            node->operators.push_back(tokens_[position_++]);
            node->children.push_back(std::move(target));
            node->children.push_back(parseExpression());
            consume(Punctuation, ";", "Expected ';'");
            return node;
        }
        if (current().type == Integer || current().type == Floating || current().type == Character || (current().type == Operator && current().text == "-") ||
            (current().type == Punctuation && current().text == "(")) {
            auto node = makeNode(NodeType::ExpressionStatement, current());
            node->children.push_back(parseExpression());
            consume(Punctuation, ";", "Expected ';'");
            return node;
        }
        return parseDeclaration();
    }

    std::unique_ptr<ASTNode> parseBlock() {
        auto node = makeNode(NodeType::Block, consume(Punctuation, "{", "Expected '{'"));
        while (current().type != EndOfFile && current().text != "}") {
            node->children.push_back(parseStatement());
        }
        consume(Punctuation, "}", "Expected '}'");
        return node;
    }

    std::unique_ptr<ASTNode> parseIf(bool expression) {
        Token token = consume(Keyword, "if", "Expected 'if'");
        NodeType type = NodeType::IfStatement;
        if (expression) {
            type = NodeType::IfExpression;
        }
        auto node = makeNode(type, token);
        consume(Punctuation, "(", "Expected '('");
        node->children.push_back(parseExpression());
        consume(Punctuation, ")", "Expected ')'");
        node->children.push_back(parseBlock());
        if (current().type == Keyword && current().text == "else") {
            ++position_;
            if (current().type == Keyword && current().text == "if") {
                auto block = makeNode(NodeType::Block, current());
                block->children.push_back(parseIf(false));
                node->children.push_back(std::move(block));
            }
            else {
                node->children.push_back(parseBlock());
            }
        }
        else if (expression) {
            error("If expression requires else");
        }
        return node;
    }

    std::unique_ptr<ASTNode> parseDeclaration() {
        bool isMutable = false;
        bool isConstant = false;
        if (current().type == Keyword && current().text == "mut") {
            ++position_;
            isMutable = true;
        }
        else if (current().type == Keyword && current().text == "const") {
            ++position_;
            isConstant = true;
        }
        std::shared_ptr<TypeInfo> type;
        if (current().type == Keyword && current().text == "function") {
            ++position_;
            if (current().type != Keyword || (current().text != "auto" && current().text != "var" && current().text != "let")) {
                throw std::runtime_error("Error: 'function' belongs in a variable or constant declaration, not a function definition.");
            }
            ++position_;
            type = std::make_shared<TypeInfo>();
            type->isFunction = true;
        }
        else {
            type = parseType();
        }
        Token name = consume(Identifier, "", "Expected identifier");
        if (current().text == "(" || current().text == "<") {
            if (isMutable || type->isFunction) {
                error("Function definitions cannot be mutable");
            }
            return parseFunction(std::move(type), name, NodeType::FunctionDefinition);
        }
        if (type->isVoid) {
            error("Variable cannot have void type");
        }
        consume(Operator, "=", "Expected '='");
        auto declaration = makeNode(NodeType::VariableDeclaration, name);
        declaration->mutableVariable = isMutable;
        declaration->constantVariable = isConstant;
        declaration->declaredType = std::move(type);
        if (current().type == Punctuation && current().text == "{") {
            declaration->children.push_back(parseInitializer());
        }
        else {
            declaration->children.push_back(parseExpression());
        }
        consume(Punctuation, ";", "Expected ';'");
        return declaration;
    }

    std::unique_ptr<ASTNode> parseFunction(std::shared_ptr<TypeInfo> type, const Token& name, NodeType kind) {
        auto function = makeNode(kind, name);
        function->declaredType = std::move(type);
        const auto scopeStart = typeNames_.size();
        if (current().text == "<") {
            if (kind == NodeType::FunctionExpression) {
                error("Generic function expressions are not supported");
            }
            ++position_;
            for (;;) {
                Token parameter = consume(Identifier, "", "Expected type parameter");
                if (parameter.text == "Array" || std::find(typeNames_.begin() + scopeStart, typeNames_.end(), parameter.text) != typeNames_.end()) {
                    error("Invalid or duplicate type parameter '" + parameter.text + "'");
                }
                typeNames_.push_back(parameter.text);
                function->typeParameters.push_back(std::move(parameter));
                if (current().text != ",") {
                    break;
                }
                ++position_;
            }
            consume(Operator, ">", "Expected '>'");
        }
        consume(Punctuation, "(", "Expected '('");
        if (current().text != ")") {
            for (;;) {
                bool mutableParameter = false;
                if (current().type == Keyword && current().text == "mut") {
                    ++position_;
                    mutableParameter = true;
                }
                auto parameterType = parseType();
                Token parameterName = consume(Identifier, "", "Expected parameter name");
                auto parameter = makeNode(NodeType::Parameter, parameterName);
                parameter->declaredType = std::move(parameterType);
                parameter->mutableVariable = mutableParameter;
                function->children.push_back(std::move(parameter));
                if (current().text != ",") {
                    break;
                }
                ++position_;
            }
        }
        consume(Punctuation, ")", "Expected ')'");
        function->children.push_back(parseBlock());
        typeNames_.resize(scopeStart);
        return function;
    }

    std::shared_ptr<TypeInfo> parseType() {
        if (current().type == Keyword && current().text == "void") {
            ++position_;
            auto type = std::make_shared<TypeInfo>();
            type->isVoid = true;
            return type;
        }
        std::string scalarName = current().text;
        std::size_t scalarTokens = 1;
        if (scalarName == "unsigned" && position_ + 1 < tokens_.size()) {
            scalarName += " " + tokens_[position_ + 1].text;
            scalarTokens = 2;
        }
        auto scalar = TypeHandler::find(scalarName);
        if (scalar) {
            auto type = std::make_shared<TypeInfo>();
            type->scalar = *scalar;
            type->isBool = *scalar == ScalarKind::Bool;
            position_ += scalarTokens;
            return type;
        }
        if (current().type == Keyword && (current().text == "auto" || current().text == "var" || current().text == "let")) {
            ++position_;
            auto type = std::make_shared<TypeInfo>();
            type->inferred = true;
            return type;
        }
        if (current().type == Identifier && current().text != "Array") {
            auto type = std::make_shared<TypeInfo>();
            type->parameterName = tokens_[position_++].text;
            return type;
        }
        consume(Identifier, "Array", "Expected type");
        consume(Operator, "<", "Expected '<'");
        auto element = parseType();
        if (element->isVoid) {
            error("Array element cannot have void type");
        }
        consume(Punctuation, ",", "Expected ','");
        Token length = consume(Integer, "", "Expected positive array length");
        std::size_t size = 0;
        auto parsed = std::from_chars(length.text.data(), length.text.data() + length.text.size(), size);
        if (parsed.ec != std::errc{} || size == 0 || size > 2147483647) {
            throw std::runtime_error("Invalid array length at " + std::to_string(length.line) + ":" + std::to_string(length.column));
        }
        consume(Operator, ">", "Expected '>'");
        return std::make_shared<TypeInfo>(std::move(element), size);
    }

    std::unique_ptr<ASTNode> parseInitializer() {
        auto node = makeNode(NodeType::ArrayInitializer, consume(Punctuation, "{", "Expected '{'"));
        if (current().text != "}") {
            for (;;) {
                if (current().text == "{") {
                    node->children.push_back(parseInitializer());
                }
                else {
                    node->children.push_back(parseExpression());
                }
                if (current().text != ",") {
                    break;
                }
                ++position_;
            }
        }
        consume(Punctuation, "}", "Expected '}'");
        return node;
    }

    std::unique_ptr<ASTNode> parseIndexes(std::unique_ptr<ASTNode> base) {
        while (current().type == Punctuation && current().text == "[") {
            auto node = makeNode(NodeType::Index, tokens_[position_++]);
            node->children.push_back(std::move(base));
            node->children.push_back(parseExpression());
            consume(Punctuation, "]", "Expected ']'");
            base = std::move(node);
        }
        return base;
    }

    std::unique_ptr<ASTNode> parseCall(std::unique_ptr<ASTNode> base) {
        std::vector<std::shared_ptr<TypeInfo>> types;
        if (current().text == "<") {
            const auto saved = position_++;
            while (TypeHandler::find(current().text) || current().text == "unsigned" || current().text == "Array" ||
                   std::find(typeNames_.begin(), typeNames_.end(), current().text) != typeNames_.end()) {
                types.push_back(parseType());
                if (current().text != ",") {
                    break;
                }
                ++position_;
                if (current().text == ">") {
                    error("Expected type argument");
                }
            }
            if (types.empty() || current().text != ">" || tokens_[position_ + 1].text != "(") {
                position_ = saved;
                return base;
            }
            ++position_;
        }
        if (current().type == Punctuation && current().text == "(") {
            auto call = makeNode(NodeType::FunctionCall, base->token);
            call->typeArguments = std::move(types);
            ++position_;
            if (current().text != ")") {
                for (;;) {
                    call->children.push_back(parseExpression());
                    if (current().text != ",") {
                        break;
                    }
                    ++position_;
                }
            }
            consume(Punctuation, ")", "Expected ')'");
            return call;
        }
        return base;
    }

    std::unique_ptr<ASTNode> parseExpression() {
        auto left = parseComparison();
        while (current().text == "&&") {
            auto expression = makeNode(NodeType::BinaryExpression, tokens_[position_++]);
            expression->children.push_back(std::move(left));
            expression->children.push_back(parseComparison());
            left = std::move(expression);
        }
        return left;
    }

    std::unique_ptr<ASTNode> parseComparison() {
        auto left = parseSum();
        std::unique_ptr<ASTNode> chain;
        while (current().type == Operator && (current().text == "==" || current().text == "!=" ||
               current().text == "<" || current().text == ">" || current().text == "<=" || current().text == ">=")) {
            Token op = tokens_[position_++];
            if (!chain) {
                chain = makeNode(NodeType::ChainedComparison, op);
                chain->children.push_back(std::move(left));
            }
            chain->operators.push_back(std::move(op));
            chain->children.push_back(parseSum());
        }
        if (chain) {
            return chain;
        }
        return left;
    }

    std::unique_ptr<ASTNode> parseSum() {
        auto left = parseTerm();
        while (current().type == Operator && (current().text == "+" || current().text == "-")) {
            Token op = tokens_[position_++];
            auto expression = makeNode(NodeType::BinaryExpression, op);
            expression->children.push_back(std::move(left));
            expression->children.push_back(parseTerm());
            left = std::move(expression);
        }
        return left;
    }

    std::unique_ptr<ASTNode> parseTerm() {
        auto left = parseUnary();
        while (current().type == Operator && (current().text == "*" || current().text == "/" || current().text == "%")) {
            Token op = tokens_[position_++];
            auto expression = makeNode(NodeType::BinaryExpression, op);
            expression->children.push_back(std::move(left));
            expression->children.push_back(parseUnary());
            left = std::move(expression);
        }
        return left;
    }

    std::unique_ptr<ASTNode> parseUnary() {
        if (current().type == Operator && current().text == "-") {
            auto node = makeNode(NodeType::UnaryExpression, tokens_[position_++]);
            node->children.push_back(parseUnary());
            return node;
        }
        auto left = parseIndexes(parsePrimary());
        if (current().text == "`") {
            auto node = makeNode(NodeType::BinaryExpression, tokens_[position_++]);
            node->children.push_back(std::move(left));
            node->children.push_back(parseUnary());
            return node;
        }
        return left;
    }

    std::unique_ptr<ASTNode> parsePrimary() {
        if (current().text == "true" || current().text == "false") {
            return makeNode(NodeType::BooleanLiteral, tokens_[position_++]);
        }
        if (TypeHandler::find(current().text) || current().text == "unsigned") {
            auto type = parseType();
            Token name = consume(Identifier, "", "Expected function name");
            return parseFunction(std::move(type), name, NodeType::FunctionExpression);
        }
        if (current().type == Keyword && current().text == "if") {
            return parseIf(true);
        }
        if (current().type == Integer) {
            return makeNode(NodeType::IntegerLiteral, tokens_[position_++]);
        }
        if (current().type == Floating) {
            return makeNode(NodeType::FloatingLiteral, tokens_[position_++]);
        }
        if (current().type == Character) {
            return makeNode(NodeType::CharacterLiteral, tokens_[position_++]);
        }
        if (current().type == Identifier) {
            return parseCall(makeNode(NodeType::Identifier, tokens_[position_++]));
        }
        if (current().type == Punctuation && current().text == "(") {
            ++position_;
            auto expression = parseExpression();
            consume(Punctuation, ")", "Expected ')'");
            return expression;
        }
        error("Expected operand");
    }
};

class Assembler {
public:
    std::string assemble(const ASTNode& program) {
        instances_.clear();
        validateTypes(program, {});
        captureRequirements_.clear();
        variableMetadata_.clear();
        callSites_.clear();
        analysisPass_ = true;
        assemblePass(program);
        propagateCaptures();
        analysisPass_ = false;
        return assemblePass(program);
    }

private:
    std::string assemblePass(const ASTNode& program) {
        if (program.type != NodeType::Program) {
            throw std::invalid_argument("Expected program node");
        }
        needsTrap_ = false;
        intrinsics_.clear();
        functions_.clear();
        globals_.clear();
        scopes_.clear();
        localFunctions_.clear();
        pendingFunctions_.clear();
        scheduled_.clear();
        genericScopes_.clear();
        outerScopes_.clear();
        nextLocalFunction_ = 0;
        const ASTNode* mainFunction = nullptr;
        for (const auto& node : program.children) {
            if (node->type != NodeType::FunctionDefinition) {
                continue;
            }
            if (!functions_.emplace(node->token.text, node.get()).second) {
                throw error(node->token, "Duplicate function definition");
            }
            if (node->token.text == "main") {
                mainFunction = node.get();
                if (!node->typeParameters.empty() || valueType(*node->declaredType) != ValueType::Int || node->children.size() != 1) {
                    throw error(node->token, "Invalid main signature");
                }
            }
            for (std::size_t i = 0; i + 1 < node->children.size(); ++i) {
                if (node->children[i]->declaredType->isVoid) {
                    throw error(node->children[i]->token, "Invalid parameter type");
                }
            }
        }
        std::string ir;
        if (mainFunction) {
            for (const auto& node : program.children) {
                if (node->type == NodeType::VariableDeclaration) {
                    ir += emitGlobal(*node);
                }
                else if (node->type != NodeType::FunctionDefinition) {
                    throw error(node->token, "Top-level statements are not allowed with explicit main");
                }
            }
        }
        for (const auto& node : program.children) {
            if (node->type == NodeType::FunctionDefinition && node->typeParameters.empty()) {
                ir += emitFunction(*node, node->token.text == "main");
            }
        }
        if (!mainFunction) {
            ir += emitFunction(program, true);
        }
        for (std::size_t i = 0; i < pendingFunctions_.size(); ++i) {
            PendingFunction pending = pendingFunctions_[i];
            outerScopes_ = std::move(pending.outerScopes);
            if (pending.generic) {
                outerScopes_ = genericScopes_[pending.generic];
            }
            ir += emitFunction(*pending.function, false, pending.symbol);
        }
        if (needsTrap_) {
            ir += "declare void @llvm.trap()\n";
        }
        for (const auto& intrinsic : intrinsics_) {
            auto separator = intrinsic.find('|');
            std::string name = intrinsic.substr(0, separator);
            std::string type = intrinsic.substr(separator + 1);
            ir += "declare { " + type + ", i1 } @" + name + "(" + type + ", " + type + ")\n";
        }
        return ir;
    }

    using ValueType = ScalarKind;
    struct Value {
        ValueType type;
        std::string operand;
        std::optional<BigInteger> constant = std::nullopt;
        std::shared_ptr<TypeInfo> arrayType;
        bool writable = false;
        const ASTNode* signature = nullptr;
        std::optional<double> floatingConstant = std::nullopt;
    };
    struct Variable {
        Value value;
        bool isMutable;
        bool stored = false;
        const ASTNode* declaration = nullptr;
        const ASTNode* owner = nullptr;
        bool compileTime = false;
    };
    struct ValueScope {
        std::string target;
        std::optional<ValueType> type;
        std::vector<std::pair<std::string, std::string>> incoming;
    };
    struct FunctionSymbol {
        const ASTNode* function;
        std::string symbol;
    };
    struct LexicalScope {
        std::unordered_map<std::string, FunctionSymbol> functions;
        std::unordered_map<std::string, Variable> variables;
    };
    struct PendingFunction {
        const ASTNode* function;
        std::string symbol;
        std::vector<LexicalScope> outerScopes;
        const ASTNode* generic = nullptr;
    };
    std::ostringstream output_;
    std::ostringstream allocations_;
    std::vector<std::unordered_map<std::string, Variable>> scopes_;
    std::vector<ValueScope> values_;
    std::unordered_map<std::string, const ASTNode*> functions_;
    std::unordered_map<std::string, Variable> globals_;
    std::vector<std::unordered_map<std::string, FunctionSymbol>> localFunctions_;
    std::vector<LexicalScope> outerScopes_;
    std::vector<PendingFunction> pendingFunctions_;
    struct CallSite {
        const ASTNode* caller;
        const ASTNode* callee;
        Token token;
        std::unordered_set<const ASTNode*> visible;
    };
    std::unordered_map<const ASTNode*, std::vector<const ASTNode*>> captureRequirements_;
    std::unordered_map<const ASTNode*, Variable> variableMetadata_;
    std::vector<CallSite> callSites_;
    std::unordered_map<const ASTNode*, std::string> capturePointers_;
    std::unordered_set<const ASTNode*> explicitCaptures_;
    const ASTNode* currentFunction_ = nullptr;
    bool currentFunctionIsLocal_ = false;
    bool analysisPass_ = false;
    std::size_t nextLocalFunction_ = 0;
    std::size_t nextRegister_ = 0;
    std::size_t nextBlock_ = 0;
    std::string currentBlock_;
    bool terminated_ = false;
    bool needsTrap_ = false;
    bool unreachableEvaluation_ = false;
    bool foldingConstants_ = false;
    bool wideConstants_ = false;
    std::unordered_set<std::string> intrinsics_;

    using Type = std::shared_ptr<TypeInfo>;
    using Substitutions = std::unordered_map<std::string, Type>;
    struct Instance {
        std::unique_ptr<ASTNode> body;
        std::string symbol;
    };
    // Both capture analysis and emission use declaration addresses as identities.
    std::unordered_map<const ASTNode*, std::unordered_map<std::string, Instance>> instances_;
    std::unordered_set<const ASTNode*> scheduled_;
    std::unordered_map<const ASTNode*, std::vector<LexicalScope>> genericScopes_;

    static void validateType(Type type, const std::unordered_set<std::string>& names, const Token& token) {
        while (type && type->element) {
            type = type->element;
        }
        if (type && !type->parameterName.empty() && !names.contains(type->parameterName)) {
            throw error(token, "Undefined type parameter '" + type->parameterName + "'");
        }
    }
    static void validateTypes(const ASTNode& node, std::unordered_set<std::string> names) {
        for (const auto& parameter : node.typeParameters) {
            names.insert(parameter.text);
        }
        validateType(node.declaredType, names, node.token);
        for (const auto& type : node.typeArguments) {
            validateType(type, names, node.token);
        }
        for (const auto& child : node.children) {
            validateTypes(*child, names);
        }
    }
    static Type substitute(const Type& type, const Substitutions& bindings) {
        if (!type) {
            return {};
        }
        if (type->element) {
            return std::make_shared<TypeInfo>(substitute(type->element, bindings), type->length);
        }
        auto found = bindings.find(type->parameterName);
        if (found != bindings.end()) {
            return found->second;
        }
        return type;
    }
    static std::unique_ptr<ASTNode> specialize(const ASTNode& node, const Substitutions& bindings) {
        auto copy = std::make_unique<ASTNode>();
        copy->type = node.type;
        copy->token = node.token;
        copy->operators = node.operators;
        copy->mutableVariable = node.mutableVariable;
        copy->constantVariable = node.constantVariable;
        copy->declaredType = substitute(node.declaredType, bindings);
        copy->typeParameters = node.typeParameters;
        for (const auto& type : node.typeArguments) {
            copy->typeArguments.push_back(substitute(type, bindings));
        }
        for (const auto& child : node.children) {
            if (child->typeParameters.empty()) {
                copy->children.push_back(specialize(*child, bindings));
            }
            else {
                auto nested = bindings;
                for (const auto& parameter : child->typeParameters) {
                    nested.erase(parameter.text);
                }
                copy->children.push_back(specialize(*child, nested));
            }
        }
        return copy;
    }
    void inferType(const TypeInfo& formal, const Type& actual, Substitutions& bindings, const Token& token) const {
        if (!formal.parameterName.empty()) {
            auto [it, inserted] = bindings.emplace(formal.parameterName, actual);
            if (!inserted && !TypeHandler::equal(*it->second, *actual)) {
                throw error(token, "Conflicting types for '" + formal.parameterName + "'");
            }
            return;
        }
        if (formal.element && actual->element && formal.length == actual->length) {
            inferType(*formal.element, actual->element, bindings, token);
        }
        else if (!TypeHandler::equal(formal, *actual)) {
            throw error(token, "Function argument type mismatch");
        }
    }
    FunctionSymbol instantiate(const ASTNode& definition, const std::vector<Type>& types,
                               const std::vector<Value>& arguments, const Token& token) {
        const auto& parameters = definition.typeParameters;
        if (!types.empty() && types.size() != parameters.size()) {
            throw error(token, "Type argument count mismatch");
        }
        Substitutions bindings;
        for (std::size_t i = 0; i < types.size(); ++i) {
            bindings.emplace(parameters[i].text, types[i]);
        }
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            const auto& argument = arguments[i];
            Type type = argument.arrayType;
            if (argument.type != ValueType::Array && argument.type != ValueType::Function && argument.type != ValueType::Void) {
                type = std::make_shared<TypeInfo>();
                type->scalar = argument.type;
                type->isBool = argument.type == ValueType::Bool;
            }
            if (!type) {
                throw error(token, "Cannot infer type from argument");
            }
            inferType(*definition.children[i]->declaredType, type, bindings, token);
        }
        std::string key;
        for (const auto& parameter : parameters) {
            if (!bindings.contains(parameter.text)) {
                throw error(token, "Cannot infer type parameter '" + parameter.text + "'");
            }
            key += TypeHandler::identity(*bindings.at(parameter.text)) + ";";
        }
        auto& instance = instances_[&definition][key];
        if (!instance.body) {
            instance.body = specialize(definition, bindings);
            instance.body->typeParameters.clear();
            instance.symbol = "c4r.generic." + definition.token.text + "." + std::to_string(scheduled_.size());
        }
        if (scheduled_.insert(instance.body.get()).second) {
            pendingFunctions_.push_back({instance.body.get(), instance.symbol, {}, &definition});
        }
        return {instance.body.get(), instance.symbol};
    }

    void propagateCaptures() {
        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto& call : callSites_) {
                auto required = captureRequirements_[call.callee];
                for (const ASTNode* declaration : required) {
                    const Variable& variable = variableMetadata_.at(declaration);
                    if (variable.owner == call.caller) {
                        if (!call.visible.contains(declaration)) {
                            throw error(call.token, "Captured variable is not in scope at the call");
                        }
                        continue;
                    }
                    auto& caller = captureRequirements_[call.caller];
                    if (std::find(caller.begin(), caller.end(), declaration) == caller.end()) {
                        caller.push_back(declaration);
                        changed = true;
                    }
                }
            }
        }
    }

    bool requiresAddress(const ASTNode* declaration) const {
        if (analysisPass_) {
            return true;
        }
        for (const auto& function : captureRequirements_) {
            if (std::find(function.second.begin(), function.second.end(), declaration) != function.second.end()) {
                return true;
            }
        }
        return false;
    }

    std::string emitFunction(const ASTNode& function, bool entryPoint, const std::string& localSymbol = "") {
        output_.str("");
        output_.clear();
        allocations_.str("");
        allocations_.clear();
        unreachableEvaluation_ = false;
        scopes_.clear();
        localFunctions_.clear();
        values_.clear();
        nextRegister_ = 0;
        nextBlock_ = 0;
        terminated_ = false;
        currentBlock_ = "entry";
        currentFunction_ = &function;
        currentFunctionIsLocal_ = !localSymbol.empty();
        capturePointers_.clear();
        explicitCaptures_.clear();
        scopes_.emplace_back();
        localFunctions_.emplace_back();
        ValueType returnType = ValueType::Int;
        if (!entryPoint) {
            returnType = valueType(*function.declaredType);
        }
        values_.push_back({"", returnType, {}});
        std::string name = "main";
        std::string parameters;
        if (!analysisPass_) {
            const auto& captures = captureRequirements_[&function];
            for (std::size_t i = 0; i < captures.size(); ++i) {
                if (!parameters.empty()) {
                    parameters += ", ";
                }
                std::string argument = "%capture" + std::to_string(i);
                parameters += "ptr " + argument;
                capturePointers_.emplace(captures[i], std::move(argument));
            }
        }
        if (function.type == NodeType::FunctionDefinition || function.type == NodeType::FunctionExpression) {
            name = function.token.text;
            if (!localSymbol.empty()) {
                name = localSymbol;
            }
            for (std::size_t i = 0; i + 1 < function.children.size(); ++i) {
                const auto& parameter = *function.children[i];
                if (scopes_.back().contains(parameter.token.text)) {
                    throw error(parameter.token, "Duplicate parameter name");
                }
                if (!parameters.empty()) {
                    parameters += ", ";
                }
                std::string argument = "%arg" + std::to_string(i);
                const auto& type = parameter.declaredType;
                std::string irType = llvmType(*type);
                parameters += irType + " " + argument;
                Value value{valueType(*type), argument};
                if (type->element) {
                    value.arrayType = type;
                    value.writable = parameter.mutableVariable;
                }
                bool stored = type->element || parameter.mutableVariable || requiresAddress(&parameter);
                if (stored) {
                    std::string storage = registerName();
                    allocations_ << "    " << storage << " = alloca " << irType << "\n";
                    output_ << "    store " << irType << " " << argument << ", ptr " << storage << "\n";
                    value.operand = std::move(storage);
                }
                Variable variable{std::move(value), parameter.mutableVariable, stored, &parameter, &function};
                if (analysisPass_) {
                    variableMetadata_.insert_or_assign(&parameter, variable);
                }
                scopes_.back().emplace(parameter.token.text, std::move(variable));
            }
            emitStatements(*function.children.back());
        }
        else {
            for (const auto& node : function.children) {
                if (node->type != NodeType::FunctionDefinition && (!terminated_ || node->type == NodeType::CaptureDeclaration)) {
                    emitStatement(*node);
                }
            }
        }
        if (!terminated_) {
            if (returnType == ValueType::Void) {
                output_ << "    ret void\n";
            }
            else if (entryPoint) {
                output_ << "    ret i32 0\n";
            }
            else {
                throw error(function.token, "Non-void function can finish without returning a value");
            }
        }
        std::string resultType = "i32";
        if (!entryPoint) {
            resultType = llvmType(*function.declaredType);
        }
        std::string linkage;
        if (!localSymbol.empty()) {
            linkage = "internal ";
        }
        return "define " + linkage + resultType + " @" + name + "(" + parameters + ") {\nentry:\n" +
            allocations_.str() + output_.str() + "}\n";
    }

    void validateGlobalConstant(const ASTNode& node) const {
        if (node.type != NodeType::BooleanLiteral && node.type != NodeType::IntegerLiteral && node.type != NodeType::FloatingLiteral &&
            node.type != NodeType::CharacterLiteral && node.type != NodeType::UnaryExpression &&
            node.type != NodeType::BinaryExpression && node.type != NodeType::ChainedComparison) {
            throw error(node.token, "Global initializer must be a constant expression");
        }
        for (const auto& child : node.children) {
            validateGlobalConstant(*child);
        }
    }

    std::string globalInitializer(const ASTNode& node, const TypeInfo& type, Value* scalar = nullptr) {
        if (type.element) {
            if (node.type != NodeType::ArrayInitializer || node.children.size() != type.length) {
                throw error(node.token, "Array initializer element count mismatch");
            }
            std::string result = "[";
            for (std::size_t i = 0; i < type.length; ++i) {
                if (i > 0) {
                    result += ", ";
                }
                result += llvmType(*type.element) + " " + globalInitializer(*node.children[i], *type.element);
            }
            return result + "]";
        }
        validateGlobalConstant(node);
        bool previous = foldingConstants_;
        bool previousWide = wideConstants_;
        foldingConstants_ = true;
        wideConstants_ = previousWide;
        Value value = emitExpression(node, valueType(type));
        foldingConstants_ = previous;
        wideConstants_ = previousWide;
        if (value.type != valueType(type) || (!value.constant && !value.floatingConstant)) {
            throw error(node.token, "Global initializer must be a constant expression");
        }
        if (TypeHandler::integer(value.type) && !TypeHandler::fits(value.type, *value.constant)) {
            throw error(node.token, "Integer constant out of range");
        }
        if (scalar) {
            *scalar = value;
        }
        return value.operand;
    }

    std::string emitGlobal(const ASTNode& node) {
        if (globals_.contains(node.token.text) || functions_.contains(node.token.text)) {
            throw error(node.token, "Duplicate global name");
        }
        std::string name = "@" + node.token.text;
        if (node.declaredType->isFunction) {
            if (node.children[0]->type == NodeType::Identifier && globals_.contains(node.children[0]->token.text)) {
                throw error(node.children[0]->token, "Global initializer cannot reference a variable");
            }
            Value value = emitFunctionValue(*node.children[0]);
            std::string initializer = value.operand;
            value.operand = name;
            globals_.emplace(node.token.text, Variable{std::move(value), node.mutableVariable, true});
            std::string kind = "constant ";
            if (node.mutableVariable) {
                kind = "global ";
            }
            return name + " = " + kind + "ptr " + initializer + "\n";
        }
        Type type = node.declaredType;
        if (type->inferred) {
            validateGlobalConstant(*node.children[0]);
            bool previousFolding = foldingConstants_;
            foldingConstants_ = true;
            Value inferred = emitExpression(*node.children[0]);
            foldingConstants_ = previousFolding;
            type = std::make_shared<TypeInfo>();
            type->scalar = inferred.type;
            type->isBool = inferred.type == ValueType::Bool;
        }
        bool previousWide = wideConstants_;
        wideConstants_ = node.constantVariable;
        Value value{valueType(*type), name};
        std::string initializer = globalInitializer(*node.children[0], *type, &value);
        wideConstants_ = previousWide;
        value.operand = name;
        if (type->element) {
            value = {ValueType::Array, name, std::nullopt, type, node.mutableVariable};
        }
        if (node.mutableVariable) {
            value.constant.reset();
            value.floatingConstant.reset();
        }
        globals_.emplace(node.token.text, Variable{std::move(value), node.mutableVariable, true, nullptr, nullptr, node.constantVariable});
        std::string kind = "constant ";
        if (node.mutableVariable) {
            kind = "global ";
        }
        return name + " = " + kind + llvmType(*type) + " " + initializer + "\n";
    }

    static std::runtime_error error(const Token& token, const std::string& message) {
        return std::runtime_error(message + " at " + std::to_string(token.line) + ":" + std::to_string(token.column));
    }
    std::string registerName() { return "%v" + std::to_string(nextRegister_++); }
    std::string blockName() { return "block" + std::to_string(nextBlock_++); }
    void startBlock(const std::string& name) {
        currentBlock_ = name;
        terminated_ = false;
        output_ << name << ":\n";
    }
    void branch(const std::string& destination) {
        output_ << "    br label %" << destination << "\n";
        terminated_ = true;
    }
    enum class BindingKind { Missing, Variable, OuterVariable, Function };
    struct Binding {
        BindingKind kind = BindingKind::Missing;
        const Variable* variable = nullptr;
        FunctionSymbol function{nullptr, ""};
    };
    Binding resolveName(const std::string& name) const {
        for (std::size_t i = scopes_.size(); i > 0; --i) {
            auto variable = scopes_[i - 1].find(name);
            if (variable != scopes_[i - 1].end()) {
                return {BindingKind::Variable, &variable->second};
            }
            auto function = localFunctions_[i - 1].find(name);
            if (function != localFunctions_[i - 1].end()) {
                return {BindingKind::Function, nullptr, function->second};
            }
        }
        for (auto it = outerScopes_.rbegin(); it != outerScopes_.rend(); ++it) {
            auto variable = it->variables.find(name);
            if (variable != it->variables.end()) {
                return {BindingKind::OuterVariable, &variable->second};
            }
            auto function = it->functions.find(name);
            if (function != it->functions.end()) {
                return {BindingKind::Function, nullptr, function->second};
            }
        }
        auto global = globals_.find(name);
        if (global != globals_.end()) {
            return {BindingKind::Variable, &global->second};
        }
        auto function = functions_.find(name);
        if (function != functions_.end()) {
            return {BindingKind::Function, nullptr, {function->second, name}};
        }
        return {};
    }
    [[noreturn]] void captureError(const Token& token) const {
        throw std::runtime_error("Error: Accessing outer variable '" + token.text + "' requires an explicit capture.");
    }
    Variable findVariable(const Token& token) const {
        Binding binding = resolveName(token.text);
        if (binding.kind == BindingKind::OuterVariable) {
            captureError(token);
        }
        if (binding.kind == BindingKind::Variable) {
            return *binding.variable;
        }
        throw error(token, "Undeclared variable '" + token.text + "'");
    }
    std::string captureAddress(const ASTNode* declaration, const Token& token) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            for (const auto& variable : *it) {
                if (variable.second.declaration == declaration) {
                    return variable.second.value.operand;
                }
            }
        }
        auto found = capturePointers_.find(declaration);
        if (found != capturePointers_.end()) {
            return found->second;
        }
        throw error(token, "Captured variable is not available at the call");
    }
    Value emitCall(const ASTNode& call) {
        const auto& token = call.token;
        const auto& arguments = call.children;
        Binding binding = resolveName(token.text);
        if (binding.kind == BindingKind::OuterVariable) {
            captureError(token);
        }
        if (!call.typeArguments.empty() && (binding.kind != BindingKind::Function || binding.function.function->typeParameters.empty())) {
            throw error(token, "Type arguments require a generic function");
        }
        if (binding.kind == BindingKind::Variable) {
            Value function = readVariable(*binding.variable);
            if (function.type != ValueType::Function) {
                throw error(token, "Variable is not callable");
            }
            return emitFunctionCall(*function.signature, function.operand, token, arguments, false);
        }
        if (binding.kind != BindingKind::Function) {
            throw error(token, "Undefined function '" + token.text + "'");
        }
        return emitFunctionCall(*binding.function.function, "@" + binding.function.symbol, token, arguments, true, call.typeArguments);
    }
    Value emitFunctionCall(const ASTNode& definition, std::string callee, const Token& token,
                           const std::vector<std::unique_ptr<ASTNode>>& arguments, bool direct,
                           const std::vector<std::shared_ptr<TypeInfo>>& types = {}) {
        if (arguments.size() + 1 != definition.children.size()) {
            throw error(token, "Function argument count mismatch");
        }
        std::vector<Value> actual;
        Substitutions explicitBindings;
        for (std::size_t i = 0; i < types.size() && i < definition.typeParameters.size(); ++i) {
            explicitBindings.emplace(definition.typeParameters[i].text, types[i]);
        }
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            const auto& argument = arguments[i];
            Type formal = substitute(definition.children[i]->declaredType, explicitBindings);
            std::optional<ValueType> expected;
            if (formal->parameterName.empty() && !formal->element) {
                expected = valueType(*formal);
            }
            Value value = emitExpression(*argument, expected);
            if (expected && value.type != *expected && canWiden(value.type, *expected)) {
                value = widen(std::move(value), *expected, argument->token);
            }
            if (value.type == ValueType::Array) {
                value.operand = loadAggregate(value);
            }
            actual.push_back(std::move(value));
        }
        const ASTNode* target = &definition;
        if (!definition.typeParameters.empty()) {
            auto instance = instantiate(definition, types, actual, token);
            target = instance.function;
            callee = "@" + instance.symbol;
        }
        const ASTNode& function = *target;
        std::string parameters;
        if (analysisPass_ && direct) {
            CallSite call{currentFunction_, &function, token, {}};
            for (const auto& scope : scopes_) {
                for (const auto& variable : scope) {
                    if (variable.second.declaration) {
                        call.visible.insert(variable.second.declaration);
                    }
                }
            }
            callSites_.push_back(std::move(call));
        }
        else if (!analysisPass_ && direct) {
            for (const ASTNode* declaration : captureRequirements_[&function]) {
                if (!parameters.empty()) {
                    parameters += ", ";
                }
                parameters += "ptr " + captureAddress(declaration, token);
            }
        }
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            const Value& value = actual[i];
            const auto& expected = *function.children[i]->declaredType;
            if (value.type != valueType(expected) || (expected.element && !TypeHandler::equal(expected, *value.arrayType))) {
                throw error(arguments[i]->token, "Function argument type mismatch");
            }
            if (!parameters.empty()) {
                parameters += ", ";
            }
            parameters += llvmType(expected) + " " + value.operand;
        }
        if (function.declaredType->isVoid) {
            output_ << "    call void " << callee << "(" << parameters << ")\n";
            return {ValueType::Void, ""};
        }
        std::string result = registerName();
        const auto& type = function.declaredType;
        output_ << "    " << result << " = call " << llvmType(*type) << " " << callee << "(" << parameters << ")\n";
        if (type->element) {
            std::string address = registerName();
            allocations_ << "    " << address << " = alloca " << llvmType(*type) << "\n";
            output_ << "    store " << llvmType(*type) << " " << result << ", ptr " << address << "\n";
            return {ValueType::Array, address, std::nullopt, type};
        }
        return {valueType(*type), result};
    }
    Value readVariable(const Variable& variable) {
        if (variable.value.type == ValueType::Array) {
            return variable.value;
        }
        if (!variable.isMutable && !variable.stored) {
            return variable.value;
        }
        std::string result = registerName();
        if (variable.value.type == ValueType::Function) {
            output_ << "    " << result << " = load ptr, ptr " << variable.value.operand << "\n";
            Value value = variable.value;
            value.operand = std::move(result);
            return value;
        }
        output_ << "    " << result << " = load " << scalarType(variable.value.type) << ", ptr " << variable.value.operand << "\n";
        Value value = variable.value;
        value.operand = std::move(result);
        return value;
    }
    std::string loadAggregate(const Value& array) {
        auto result = registerName();
        output_ << "    " << result << " = load " << llvmType(*array.arrayType) << ", ptr " << array.operand << "\n";
        return result;
    }
    static ValueType valueType(const TypeInfo& type) {
        if (type.element) {
            return ValueType::Array;
        }
        if (type.isVoid) {
            return ValueType::Void;
        }
        if (type.isBool) {
            return ValueType::Bool;
        }
        return type.scalar;
    }
    static std::string scalarType(ValueType type) {
        return std::string(TypeHandler::get(type).llvm);
    }
    std::string llvmType(const TypeInfo& type) const {
        if (!type.element) {
            return scalarType(valueType(type));
        }
        return "[" + std::to_string(type.length) + " x " + llvmType(*type.element) + "]";
    }
    struct ElementAddress {
        std::shared_ptr<TypeInfo> type;
        std::string address;
        bool writable;
    };
    ElementAddress emitIndexAddress(const ASTNode& node) {
        Value base = emitExpression(*node.children[0]);
        if (base.type != ValueType::Array) {
            throw error(node.token, "Cannot index a non-array value");
        }
        Value index = emitExpression(*node.children[1]);
        if (!TypeHandler::integer(index.type)) {
            throw error(node.token, "Array index must be an integer");
        }
        if (index.constant && (*index.constant < 0 || *index.constant >= static_cast<long long>(base.arrayType->length))) {
            throw error(node.token, "Array index out of bounds");
        }
        const auto& indexType = TypeHandler::get(index.type);
        std::string indexOperand = index.operand;
        if (indexType.bits < 64) {
            indexOperand = registerName();
            std::string extension = "zext";
            if (indexType.isSigned) {
                extension = "sext";
            }
            output_ << "    " << indexOperand << " = " << extension << " " << indexType.llvm
                    << " " << index.operand << " to i64\n";
        }
        if (!index.constant) {
            needsTrap_ = true;
            std::string nonnegative = registerName();
            std::string belowLength = registerName();
            std::string valid = registerName();
            std::string validBlock = blockName();
            std::string trapBlock = blockName();
            output_ << "    " << nonnegative << " = icmp sge i64 " << indexOperand << ", 0\n";
            output_ << "    " << belowLength << " = icmp ult i64 " << indexOperand << ", " << base.arrayType->length << "\n";
            output_ << "    " << valid << " = and i1 " << nonnegative << ", " << belowLength << "\n";
            output_ << "    br i1 " << valid << ", label %" << validBlock << ", label %" << trapBlock << "\n";
            startBlock(trapBlock);
            output_ << "    call void @llvm.trap()\n    unreachable\n";
            startBlock(validBlock);
        }
        std::string address = registerName();
        output_ << "    " << address << " = getelementptr " << llvmType(*base.arrayType)
                << ", ptr " << base.operand << ", i32 0, i64 " << indexOperand << "\n";
        return {base.arrayType->element, address, base.writable};
    }
    void initializeArray(const ASTNode& initializer, const TypeInfo& type, const std::string& address) {
        if (initializer.type != NodeType::ArrayInitializer) {
            Value source = emitExpression(initializer);
            if (source.type != ValueType::Array || !TypeHandler::equal(*source.arrayType, type)) {
                throw error(initializer.token, "Array initializer type mismatch");
            }
            auto copy = loadAggregate(source);
            output_ << "    store " << llvmType(type) << " " << copy << ", ptr " << address << "\n";
            return;
        }
        if (initializer.children.size() != type.length) {
            throw error(initializer.token, "Array initializer element count mismatch");
        }
        for (std::size_t i = 0; i < type.length; ++i) {
            const ASTNode& element = *initializer.children[i];
            std::string elementAddress = registerName();
            output_ << "    " << elementAddress << " = getelementptr " << llvmType(type)
                    << ", ptr " << address << ", i32 0, i32 " << i << "\n";
            if (type.element->element) {
                initializeArray(element, *type.element, elementAddress);
            }
            else {
                if (element.type == NodeType::ArrayInitializer) {
                    throw error(element.token, "Array initializer element type mismatch");
                }
                Value value = emitExpression(element, valueType(*type.element));
                if (value.type != valueType(*type.element)) {
                    throw error(element.token, "Array initializer element type mismatch");
                }
                output_ << "    store " << llvmType(*type.element) << " " << value.operand << ", ptr " << elementAddress << "\n";
            }
        }
    }
    std::vector<LexicalScope> snapshotScopes() const {
        std::vector<LexicalScope> outer = outerScopes_;
        for (std::size_t i = 0; i < scopes_.size(); ++i) {
            LexicalScope scope;
            scope.functions = localFunctions_[i];
            for (const auto& variable : scopes_[i]) {
                scope.variables.emplace(variable.first, variable.second);
            }
            outer.push_back(std::move(scope));
        }
        return outer;
    }
    FunctionSymbol scheduleFunctionExpression(const ASTNode& node) {
        if (node.declaredType->element) {
            throw error(node.token, "Array function return types are not supported");
        }
        for (std::size_t i = 0; i + 1 < node.children.size(); ++i) {
            if (node.children[i]->declaredType->isVoid) {
                throw error(node.children[i]->token, "Invalid parameter type");
            }
        }
        FunctionSymbol symbol{&node, "c4r.local." + std::to_string(nextLocalFunction_++)};
        auto outer = snapshotScopes();
        LexicalScope self;
        self.functions.emplace(node.token.text, symbol);
        outer.push_back(std::move(self));
        pendingFunctions_.push_back({&node, symbol.symbol, std::move(outer)});
        return symbol;
    }
    bool sameSignature(const ASTNode& left, const ASTNode& right) const {
        if (!TypeHandler::equal(*left.declaredType, *right.declaredType) || left.children.size() != right.children.size()) {
            return false;
        }
        for (std::size_t i = 0; i + 1 < left.children.size(); ++i) {
            const auto& a = *left.children[i]->declaredType;
            const auto& b = *right.children[i]->declaredType;
            if (!TypeHandler::equal(a, b)) {
                return false;
            }
        }
        return true;
    }
    Value emitFunctionValue(const ASTNode& node) {
        FunctionSymbol symbol{nullptr, ""};
        if (node.type == NodeType::FunctionExpression) {
            symbol = scheduleFunctionExpression(node);
        }
        else if (node.type == NodeType::Identifier) {
            Binding binding = resolveName(node.token.text);
            if (binding.kind == BindingKind::OuterVariable) {
                captureError(node.token);
            }
            if (binding.kind == BindingKind::Variable) {
                Value value = readVariable(*binding.variable);
                if (value.type != ValueType::Function) {
                    throw error(node.token, "Expected function value");
                }
                return value;
            }
            if (binding.kind != BindingKind::Function) {
                throw error(node.token, "Expected function value");
            }
            symbol = binding.function;
        }
        else {
            throw error(node.token, "Expected function value");
        }
        if (!symbol.function->typeParameters.empty()) {
            throw error(node.token, "Cannot store a generic function");
        }
        if (!analysisPass_ && !captureRequirements_[symbol.function].empty()) {
            throw error(node.token, "Cannot store a function requiring captures");
        }
        return {ValueType::Function, "@" + symbol.symbol, std::nullopt, nullptr, false, symbol.function};
    }
    void emitStatements(const ASTNode& node) {
        for (const auto& child : node.children) {
            if (child->type != NodeType::FunctionDefinition) {
                continue;
            }
            if (scopes_.back().contains(child->token.text) || localFunctions_.back().contains(child->token.text)) {
                throw error(child->token, "Duplicate declaration");
            }
            for (std::size_t i = 0; i + 1 < child->children.size(); ++i) {
                const auto& parameter = *child->children[i];
                if (parameter.declaredType->isVoid) {
                    throw error(parameter.token, "Invalid parameter type");
                }
            }
            std::string symbol = "c4r.local." + std::to_string(nextLocalFunction_++);
            localFunctions_.back().emplace(child->token.text, FunctionSymbol{child.get(), std::move(symbol)});
        }
        for (const auto& child : node.children) {
            if (child->type == NodeType::FunctionDefinition) {
                std::vector<LexicalScope> outer = snapshotScopes();
                if (!child->typeParameters.empty()) {
                    genericScopes_[child.get()] = std::move(outer);
                    continue;
                }
                pendingFunctions_.push_back({child.get(), localFunctions_.back().at(child->token.text).symbol, std::move(outer)});
            }
            else if (!terminated_ || child->type == NodeType::CaptureDeclaration) {
                emitStatement(*child);
            }
        }
    }
    void emitBlock(const ASTNode& node) {
        scopes_.emplace_back();
        localFunctions_.emplace_back();
        emitStatements(node);
        localFunctions_.pop_back();
        scopes_.pop_back();
    }
    void emitStatement(const ASTNode& node) {
        if (node.type == NodeType::Block) {
            emitBlock(node);
        }
        else if (node.type == NodeType::CaptureDeclaration) {
            if (!currentFunctionIsLocal_) {
                throw error(node.token, "Capture is only allowed inside a local function");
            }
            for (const Token& name : node.operators) {
                Binding binding = resolveName(name.text);
                if (binding.kind == BindingKind::Variable && binding.variable->declaration &&
                    explicitCaptures_.contains(binding.variable->declaration)) {
                    throw error(name, "Duplicate capture");
                }
                if (binding.kind != BindingKind::OuterVariable || !binding.variable->declaration) {
                    throw error(name, "Capture requires an outer local variable or parameter");
                }
                Variable variable = *binding.variable;
                if (!explicitCaptures_.insert(variable.declaration).second) {
                    throw error(name, "Duplicate capture");
                }
                if (analysisPass_) {
                    auto& required = captureRequirements_[currentFunction_];
                    if (std::find(required.begin(), required.end(), variable.declaration) == required.end()) {
                        required.push_back(variable.declaration);
                    }
                    variable.value.operand = "%capture.analysis";
                }
                else {
                    variable.value.operand = capturePointers_.at(variable.declaration);
                }
                variable.stored = true;
                scopes_.back().emplace(name.text, std::move(variable));
            }
        }
        else if (node.type == NodeType::VariableDeclaration) {
            if (scopes_.back().contains(node.token.text) || localFunctions_.back().contains(node.token.text)) {
                throw error(node.token, "Duplicate declaration '" + node.token.text + "'");
            }
            if (node.declaredType->isFunction) {
                Value value = emitFunctionValue(*node.children[0]);
                bool stored = node.mutableVariable || requiresAddress(&node);
                if (stored) {
                    std::string storage = registerName();
                    allocations_ << "    " << storage << " = alloca ptr\n";
                    output_ << "    store ptr " << value.operand << ", ptr " << storage << "\n";
                    value.operand = std::move(storage);
                }
                Variable variable{std::move(value), node.mutableVariable, stored, &node, currentFunction_};
                if (analysisPass_) {
                    variableMetadata_.insert_or_assign(&node, variable);
                }
                scopes_.back().emplace(node.token.text, std::move(variable));
                return;
            }
            if (node.declaredType->element) {
                std::string storage = registerName();
                allocations_ << "    " << storage << " = alloca " << llvmType(*node.declaredType) << "\n";
                initializeArray(*node.children[0], *node.declaredType, storage);
                Value value{ValueType::Array, storage, std::nullopt, node.declaredType, node.mutableVariable};
                Variable variable{std::move(value), node.mutableVariable, true, &node, currentFunction_};
                if (analysisPass_) {
                    variableMetadata_.insert_or_assign(&node, variable);
                }
                scopes_.back().emplace(node.token.text, std::move(variable));
                return;
            }
            if (node.children[0]->type == NodeType::ArrayInitializer) {
                throw error(node.token, "Expected int initializer");
            }
            bool previousFolding = foldingConstants_;
            bool previousWide = wideConstants_;
            if (node.constantVariable) {
                foldingConstants_ = true;
                wideConstants_ = true;
            }
            Value value = emitExpression(*node.children[0], node.declaredType->inferred ? std::nullopt : std::optional<ValueType>(valueType(*node.declaredType)));
            foldingConstants_ = previousFolding;
            wideConstants_ = previousWide;
            if (node.constantVariable && !value.constant && !value.floatingConstant) {
                throw error(node.token, "Const initializer must be a constant expression");
            }
            if (node.constantVariable && TypeHandler::integer(value.type) && !TypeHandler::fits(value.type, *value.constant)) {
                throw error(node.token, "Integer constant out of range: " + value.constant->str() + " for " + std::string(TypeHandler::get(value.type).name));
            }
            ValueType declared = valueType(*node.declaredType);
            if (node.declaredType->inferred) {
                declared = value.type;
            }
            if (value.type != declared && canWiden(value.type, declared)) {
                value = widen(std::move(value), declared, node.token);
            }
            if (value.type != declared) {
                throw error(node.token, "Initializer type mismatch");
            }
            bool stored = node.mutableVariable || requiresAddress(&node);
            if (stored) {
                std::string storage = registerName();
                allocations_ << "    " << storage << " = alloca " << scalarType(declared) << "\n";
                output_ << "    store " << scalarType(declared) << " " << value.operand << ", ptr " << storage << "\n";
                value.operand = std::move(storage);
            }
            if (node.mutableVariable) {
                value.constant.reset();
                value.floatingConstant.reset();
            }
            Variable variable{std::move(value), node.mutableVariable, stored, &node, currentFunction_, node.constantVariable};
            if (analysisPass_) {
                variableMetadata_.insert_or_assign(&node, variable);
            }
            scopes_.back().emplace(node.token.text, std::move(variable));
        }
        else if (node.type == NodeType::Assignment) {
            if (node.children[0]->type != NodeType::Identifier && node.children[0]->type != NodeType::Index) {
                throw error(node.token, "Assignment requires a variable or array element");
            }
            Variable variable = findVariable(node.token);
            if (!variable.isMutable) {
                throw error(node.token, "Cannot assign to immutable variable '" + node.token.text + "'");
            }
            const Token& assignment = node.operators[0];
            std::string address = variable.value.operand;
            if (node.children[0]->type == NodeType::Index) {
                ElementAddress element = emitIndexAddress(*node.children[0]);
                if (!element.writable) {
                    throw error(node.token, "Cannot assign to immutable array");
                }
                if (element.type->element) {
                    throw error(node.token, "Array assignment is not supported");
                }
                address = element.address;
                variable = {{valueType(*element.type), address}, true};
            }
            else if (variable.value.type == ValueType::Array) {
                throw error(node.token, "Array assignment is not supported");
            }
            if (variable.value.type == ValueType::Function) {
                if (assignment.text != "=") {
                    throw error(node.token, "Function assignment requires '='");
                }
                Value value = emitFunctionValue(*node.children[1]);
                if (!sameSignature(*variable.value.signature, *value.signature)) {
                    throw error(node.token, "Function signature mismatch");
                }
                output_ << "    store ptr " << value.operand << ", ptr " << address << "\n";
                return;
            }
            std::optional<Value> left;
            if (assignment.text != "=") {
                left = readVariable(variable);
            }
            Value value = emitExpression(*node.children[1], variable.value.type);
            if (left) {
                Token operation = assignment;
                operation.text.pop_back();
                value = emitBinary(operation, *left, value);
            }
            if (value.type != variable.value.type && canWiden(value.type, variable.value.type)) {
                value = widen(std::move(value), variable.value.type, node.token);
            }
            if (value.type != variable.value.type) {
                throw error(node.token, "Assignment type mismatch");
            }
            output_ << "    store " << scalarType(value.type) << " " << value.operand << ", ptr " << address << "\n";
        }
        else if (node.type == NodeType::WhileStatement) {
            std::string conditionBlock = blockName();
            std::string bodyBlock = blockName();
            std::string exitBlock = blockName();
            branch(conditionBlock);
            startBlock(conditionBlock);
            Value condition = emitExpression(*node.children[0]);
            if (condition.type != ValueType::Bool) {
                throw error(node.token, "While condition must be bool");
            }
            output_ << "    br i1 " << condition.operand << ", label %" << bodyBlock << ", label %" << exitBlock << "\n";
            startBlock(bodyBlock);
            bool wasUnreachable = unreachableEvaluation_;
            unreachableEvaluation_ = wasUnreachable || (condition.constant && *condition.constant == 0);
            emitBlock(*node.children[1]);
            unreachableEvaluation_ = wasUnreachable;
            if (!terminated_) {
                branch(conditionBlock);
            }
            startBlock(exitBlock);
        }
        else if (node.type == NodeType::Return) {
            Value value{ValueType::Void, ""};
            if (!node.children.empty()) {
                value = emitExpression(*node.children[0], values_.back().type);
                if (values_.back().type && value.type != *values_.back().type && canWiden(value.type, *values_.back().type)) {
                    value = widen(std::move(value), *values_.back().type, node.token);
                }
                if (value.type == ValueType::Void) {
                    throw error(node.token, "Void function cannot be used as a value");
                }
            }

            auto& scope = values_.back();
            if (scope.type && *scope.type != value.type) {
                throw error(node.token, "Return type mismatch");
            }
            scope.type = value.type;
            if (value.type == ValueType::Array) {
                if (!scope.target.empty() || !TypeHandler::equal(*value.arrayType, *currentFunction_->declaredType)) {
                    throw error(node.token, "Array return type mismatch");
                }
                auto result = loadAggregate(value);
                output_ << "    ret " << llvmType(*value.arrayType) << " " << result << "\n";
                terminated_ = true;
                return;
            }
            if (scope.target.empty()) {
                if (value.type == ValueType::Void) {
                    output_ << "    ret void\n";
                }
                else {
                    output_ << "    ret " << scalarType(value.type) << " " << value.operand << "\n";
                }
                terminated_ = true;
            }
            else {
                if (value.type == ValueType::Void) {
                    throw error(node.token, "If expression requires a return value");
                }
                scope.incoming.emplace_back(value.operand, currentBlock_);
                branch(scope.target);
            }
        }
        else if (node.type == NodeType::IfStatement) {
            emitIf(node, false);
        }
        else if (node.type == NodeType::ExpressionStatement) {
            emitExpression(*node.children[0]);
        }
        else {
            throw error(node.token, "Invalid statement");
        }
    }
    Value emitIf(const ASTNode& node, bool expression, std::optional<ValueType> expected = std::nullopt) {
        Value condition = emitExpression(*node.children[0]);
        if (condition.type != ValueType::Bool) {
            throw error(node.token, "If condition must be bool");
        }
        std::string yes = blockName();
        std::string no = blockName();
        std::string merge = blockName();
        output_ << "    br i1 " << condition.operand << ", label %" << yes << ", label %" << no << "\n";
        if (expression) {
            values_.push_back({merge, expected, {}});
        }
        bool wasUnreachable = unreachableEvaluation_;
        unreachableEvaluation_ = wasUnreachable || (condition.constant && *condition.constant == 0);
        startBlock(yes);
        emitBlock(*node.children[1]);
        bool yesFalls = !terminated_;
        if (yesFalls) {
            if (expression) {
                throw error(node.token, "If expression has a path without a value");
            }
            branch(merge);
        }
        startBlock(no);
        unreachableEvaluation_ = wasUnreachable || (condition.constant && *condition.constant != 0);
        if (node.children.size() == 3) {
            emitBlock(*node.children[2]);
        }
        bool noFalls = !terminated_;
        if (noFalls) {
            if (expression) {
                throw error(node.token, "If expression has a path without a value");
            }
            branch(merge);
        }
        unreachableEvaluation_ = wasUnreachable;
        if (expression) {
            ValueScope scope = std::move(values_.back());
            values_.pop_back();
            if (!scope.type || scope.incoming.empty()) {
                throw error(node.token, "If expression has no return value");
            }
            startBlock(merge);
            std::string result = registerName();
            output_ << "    " << result << " = phi ";
            output_ << scalarType(*scope.type) << " ";
            for (std::size_t i = 0; i < scope.incoming.size(); ++i) {
                if (i != 0) {
                    output_ << ", ";
                }
                output_ << "[ " << scope.incoming[i].first << ", %" << scope.incoming[i].second << " ]";
            }
            output_ << "\n";
            return {*scope.type, result};
        }
        if (yesFalls || noFalls) {
            startBlock(merge);
        }
        else {
            terminated_ = true;
        }
        return {ValueType::Int, "0"};
    }
    static std::string floatingOperand(double value, ValueType type) {
        if (type == ValueType::Float) {
            value = static_cast<double>(static_cast<float>(value));
        }
        std::ostringstream text;
        text << "0x" << std::uppercase << std::hex << std::setfill('0') << std::setw(16)
             << std::bit_cast<std::uint64_t>(value);
        return text.str();
    }
    Value numericLiteral(const Token& token, std::optional<ValueType> expected, bool negative = false) {
        bool fractional = token.type == Floating;
        ValueType type = fractional ? ValueType::Double : ValueType::Int;
        if (expected && (TypeHandler::integer(*expected) || TypeHandler::floating(*expected))) {
            type = *expected;
        }
        if (fractional && !TypeHandler::floating(type)) {
            throw error(token, "Floating literal requires a floating type");
        }
        if (TypeHandler::floating(type)) {
            double value = 0;
            auto parsed = std::from_chars(token.text.data(), token.text.data() + token.text.size(), value);
            if (parsed.ec != std::errc{} || !std::isfinite(value)) {
                throw error(token, "Floating literal out of range");
            }
            if (negative) {
                value = -value;
            }
            if (type == ValueType::Float) {
                float narrowed = static_cast<float>(value);
                if (!std::isfinite(narrowed) || (narrowed == 0 && value != 0)) {
                    throw error(token, "Floating literal out of range");
                }
                value = narrowed;
            }
            Value result{type, floatingOperand(value, type)};
            result.floatingConstant = value;
            return result;
        }
        BigInteger value(token.text);
        if (negative) {
            value = -value;
        }
        if (!wideConstants_ && !TypeHandler::fits(type, value)) {
            throw error(token, "Integer literal out of range: " + value.str() + " for " + std::string(TypeHandler::get(type).name));
        }
        return {type, value.str(), value};
    }
    std::optional<ValueType> numericHint(const ASTNode& node) const {
        if (node.type == NodeType::Identifier) {
            auto binding = resolveName(node.token.text);
            if (binding.kind == BindingKind::Variable) {
                auto type = binding.variable->value.type;
                if (TypeHandler::integer(type) || TypeHandler::floating(type) || type == ValueType::UniChar) {
                    return type;
                }
            }
        }
        if (node.type == NodeType::BinaryExpression || node.type == NodeType::UnaryExpression) {
            for (const auto& child : node.children) {
                auto hint = numericHint(*child);
                if (hint) {
                    return hint;
                }
            }
        }
        return std::nullopt;
    }
    Value emitExpression(const ASTNode& node, std::optional<ValueType> expected = std::nullopt) {
        if (node.type == NodeType::BooleanLiteral) {
            return {ValueType::Bool, node.token.text, node.token.text == "true"};
        }
        if (node.type == NodeType::FunctionExpression) {
            FunctionSymbol symbol = scheduleFunctionExpression(node);
            std::vector<std::unique_ptr<ASTNode>> arguments;
            return emitFunctionCall(node, "@" + symbol.symbol, node.token, arguments, true);
        }
        if (node.type == NodeType::IntegerLiteral || node.type == NodeType::FloatingLiteral) {
            return numericLiteral(node.token, expected);
        }
        if (node.type == NodeType::CharacterLiteral) {
            std::uint32_t code;
            try {
                code = decodeCharacter(node.token.text);
            }
            catch (const std::runtime_error& exception) {
                throw error(node.token, exception.what());
            }
            ValueType type = ValueType::UniChar;
            if (expected) {
                type = *expected;
            }
            BigInteger value(static_cast<long long>(code));
            if (type != ValueType::UniChar && (!TypeHandler::integer(type) || !TypeHandler::fits(type, value))) {
                throw error(node.token, "Character literal out of range for expected type");
            }
            return {type, value.str(), value};
        }
        if (node.type == NodeType::Identifier) {
            Binding binding = resolveName(node.token.text);
            if (binding.kind == BindingKind::OuterVariable) {
                captureError(node.token);
            }
            if (binding.kind == BindingKind::Variable) {
                if (foldingConstants_ && !binding.variable->compileTime) {
                    throw error(node.token, "Constant expression requires a const variable");
                }
                if (foldingConstants_) {
                    Value value = binding.variable->value;
                    if (value.constant) {
                        value.operand = value.constant->str();
                    }
                    else if (value.floatingConstant) {
                        value.operand = floatingOperand(*value.floatingConstant, value.type);
                    }
                    return value;
                }
                Value value = readVariable(*binding.variable);
                if (value.type == ValueType::Function) {
                    std::vector<std::unique_ptr<ASTNode>> arguments;
                    return emitFunctionCall(*value.signature, value.operand, node.token, arguments, false);
                }
                return value;
            }
            if (binding.kind == BindingKind::Function) {
                return emitCall(node);
            }
            throw error(node.token, "Undeclared identifier '" + node.token.text + "'");
        }
        if (node.type == NodeType::FunctionCall) {
            return emitCall(node);
        }
        if (node.type == NodeType::Index) {
            ElementAddress element = emitIndexAddress(node);
            if (element.type->element) {
                return {ValueType::Array, element.address, std::nullopt, element.type, element.writable};
            }
            std::string result = registerName();
            output_ << "    " << result << " = load " << llvmType(*element.type) << ", ptr " << element.address << "\n";
            return {valueType(*element.type), result};
        }
        if (node.type == NodeType::IfExpression) {
            return emitIf(node, true, expected);
        }
        if (node.type == NodeType::ChainedComparison) {
            auto hint = numericHint(*node.children[0]);
            if (!hint) {
                hint = numericHint(*node.children[1]);
            }
            Value left = emitExpression(*node.children[0], hint);
            std::vector<std::string> falseBlocks;
            std::string merge;
            if (node.children.size() > 2) {
                merge = blockName();
            }
            Value result{ValueType::Bool, ""};
            bool knownFalse = false;
            for (std::size_t i = 1; i < node.children.size(); ++i) {
                bool wasUnreachable = unreachableEvaluation_;
                if (knownFalse) {
                    unreachableEvaluation_ = true;
                }
                std::optional<ValueType> expected;
                if (TypeHandler::integer(left.type) || TypeHandler::floating(left.type) || left.type == ValueType::UniChar) {
                    expected = left.type;
                }
                Value right = emitExpression(*node.children[i], expected);
                unreachableEvaluation_ = wasUnreachable;
                result = emitBinary(node.operators[i - 1], left, right);
                if (result.constant && *result.constant == 0) {
                    knownFalse = true;
                }
                left = std::move(right);
                if (i + 1 < node.children.size()) {
                    std::string next = blockName();
                    falseBlocks.push_back(currentBlock_);
                    output_ << "    br i1 " << result.operand << ", label %" << next << ", label %" << merge << "\n";
                    startBlock(next);
                }
            }
            if (!falseBlocks.empty()) {
                std::string lastBlock = currentBlock_;
                branch(merge);
                startBlock(merge);
                std::string combined = registerName();
                output_ << "    " << combined << " = phi i1 ";
                for (const auto& block : falseBlocks) {
                    output_ << "[ false, %" << block << " ], ";
                }
                output_ << "[ " << result.operand << ", %" << lastBlock << " ]\n";
                result.operand = combined;
                if (knownFalse) {
                    result.constant = 0;
                }
                else {
                    result.constant.reset();
                }
            }
            return result;
        }
        if (node.type == NodeType::UnaryExpression) {
            const auto& child = *node.children[0];
            if (child.type == NodeType::IntegerLiteral || child.type == NodeType::FloatingLiteral) {
                return numericLiteral(child.token, expected, true);
            }
            Value operand = emitExpression(child, expected);
            if (!TypeHandler::integer(operand.type) && !TypeHandler::floating(operand.type)) {
                throw error(node.token, "Unary minus requires a numeric operand");
            }
            if (operand.constant) {
                BigInteger value = -*operand.constant;
                if (!wideConstants_ && !TypeHandler::fits(operand.type, value)) {
                    throw error(node.token, "Integer overflow");
                }
                if (foldingConstants_) {
                    return {operand.type, value.str(), value};
                }
            }
            if (TypeHandler::integer(operand.type) && !operand.constant) {
                return checkedArithmetic(node.token, "sub", {operand.type, "0", BigInteger(0)}, operand);
            }
            if (foldingConstants_ && operand.floatingConstant) {
                double value = -*operand.floatingConstant;
                Value result{operand.type, floatingOperand(value, operand.type)};
                result.floatingConstant = value;
                return result;
            }
            std::string result = registerName();
            if (TypeHandler::floating(operand.type)) {
                output_ << "    " << result << " = fneg " << scalarType(operand.type) << " " << operand.operand << "\n";
            }
            else {
                output_ << "    " << result << " = sub " << scalarType(operand.type) << " 0, " << operand.operand << "\n";
            }
            std::optional<BigInteger> constant;
            if (operand.constant) {
                constant = -*operand.constant;
            }
            return {operand.type, result, constant};
        }
        if (node.type != NodeType::BinaryExpression) {
            throw error(node.token, "Invalid expression");
        }
        auto hint = expected;
        if (!hint) {
            hint = numericHint(*node.children[0]);
        }
        if (!hint) {
            hint = numericHint(*node.children[1]);
        }
        Value left = emitExpression(*node.children[0], hint);
        if (node.token.text == "&&") {
            if (left.type != ValueType::Bool) {
                throw error(node.token, "Expected bool operand");
            }
            auto from = currentBlock_;
            auto next = blockName();
            auto merge = blockName();
            output_ << "    br i1 " << left.operand << ", label %" << next << ", label %" << merge << "\n";
            startBlock(next);
            bool previous = unreachableEvaluation_;
            unreachableEvaluation_ = previous || left.constant == 0;
            Value right = emitExpression(*node.children[1]);
            unreachableEvaluation_ = previous;
            if (right.type != ValueType::Bool) {
                throw error(node.token, "Expected bool operand");
            }
            auto last = currentBlock_;
            branch(merge);
            startBlock(merge);
            auto result = registerName();
            output_ << "    " << result << " = phi i1 [ false, %" << from << " ], [ " << right.operand << ", %" << last << " ]\n";
            return {ValueType::Bool, result};
        }
        Value right = emitExpression(*node.children[1], hint);
        return emitBinary(node.token, left, right);
    }
    Value checkedArithmetic(const Token& token, const std::string& operation, const Value& left, const Value& right) {
        const auto& type = TypeHandler::get(left.type);
        std::string prefix = "u";
        if (type.isSigned) {
            prefix = "s";
        }
        std::string intrinsic = "llvm." + prefix + operation + ".with.overflow." + std::string(type.llvm);
        intrinsics_.insert(intrinsic + "|" + std::string(type.llvm));
        needsTrap_ = true;
        std::string pair = registerName();
        std::string result = registerName();
        std::string overflow = registerName();
        std::string trap = blockName();
        std::string valid = blockName();
        output_ << "    " << pair << " = call { " << type.llvm << ", i1 } @" << intrinsic
                << "(" << type.llvm << " " << left.operand << ", " << type.llvm << " " << right.operand << ")\n";
        output_ << "    " << result << " = extractvalue { " << type.llvm << ", i1 } " << pair << ", 0\n";
        output_ << "    " << overflow << " = extractvalue { " << type.llvm << ", i1 } " << pair << ", 1\n";
        output_ << "    br i1 " << overflow << ", label %" << trap << ", label %" << valid << "\n";
        startBlock(trap);
        output_ << "    call void @llvm.trap()\n    unreachable\n";
        startBlock(valid);
        return {left.type, result};
    }

    bool canWiden(ValueType from, ValueType to) const {
        if (from == to) {
            return true;
        }
        if (TypeHandler::floating(from) && TypeHandler::floating(to)) {
            return from == ValueType::Float && to == ValueType::Double;
        }
        if (!TypeHandler::integer(from) || !TypeHandler::integer(to)) {
            return false;
        }
        const auto& source = TypeHandler::get(from);
        const auto& target = TypeHandler::get(to);
        return source.bits < target.bits && (source.isSigned == target.isSigned || target.isSigned);
    }
    Value widen(Value value, ValueType target, const Token& token) {
        if (value.type == target) {
            return value;
        }
        if (!canWiden(value.type, target)) {
            throw error(token, "Numeric type mismatch");
        }
        std::string instruction;
        if (TypeHandler::floating(value.type)) {
            instruction = "fpext";
        }
        else if (TypeHandler::get(value.type).isSigned) {
            instruction = "sext";
        }
        else {
            instruction = "zext";
        }
        if (foldingConstants_) {
            if (value.floatingConstant) {
                value.operand = floatingOperand(*value.floatingConstant, target);
            }
        }
        else {
            std::string result = registerName();
            output_ << "    " << result << " = " << instruction << " " << scalarType(value.type) << " "
                    << value.operand << " to " << scalarType(target) << "\n";
            value.operand = std::move(result);
        }
        value.type = target;
        return value;
    }
    Value emitBinary(const Token& token, Value left, Value right) {
        const std::string& op = token.text;
        if (left.type != right.type) {
            if (canWiden(left.type, right.type)) {
                left = widen(std::move(left), right.type, token);
            }
            else if (canWiden(right.type, left.type)) {
                right = widen(std::move(right), left.type, token);
            }
        }
        bool comparison = op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=";
        bool integer = TypeHandler::integer(left.type);
        bool floating = TypeHandler::floating(left.type);
        bool equalityType = (left.type == ValueType::Bool || left.type == ValueType::UniChar) && (op == "==" || op == "!=");
        if (left.type != right.type || (!integer && !floating && !equalityType)) {
            throw error(token, "Operand type mismatch");
        }
        if (op == "`") {
            if (!integer) {
                throw error(token, "Integer exponentiation requires integers");
            }
            if (left.constant && right.constant) {
                BigInteger value = BigInteger::power(*left.constant, *right.constant);
                if (!wideConstants_ && !TypeHandler::fits(left.type, value) && !unreachableEvaluation_) {
                    throw error(token, "Integer overflow");
                }
                return {left.type, value.str(), value};
            }
            throw error(token, "Integer exponentiation requires constant operands");
        }
        std::optional<BigInteger> constant;
        std::optional<double> floatingConstant;
        if (left.constant && right.constant) {
            const auto& a = *left.constant;
            const auto& b = *right.constant;
            if (comparison) {
                if (op == "==") { constant = a == b; }
                else if (op == "!=") { constant = a != b; }
                else if (op == "<") { constant = a < b; }
                else if (op == ">") { constant = a > b; }
                else if (op == "<=") { constant = a <= b; }
                else if (op == ">=") { constant = a >= b; }
            }
            else {
                bool valid = true;
                if (op == "+") { constant = a + b; }
                else if (op == "-") { constant = a - b; }
                else if (op == "*") { constant = a * b; }
                else if (op == "/" || op == "%") {
                    if (b == 0) {
                        if (!unreachableEvaluation_) {
                            throw error(token, "Division by zero");
                        }
                        valid = false;
                    }
                    else if (op == "/") { constant = a / b; }
                    else { constant = a % b; }
                }
                else { valid = false; }
                if (valid && constant && !wideConstants_ && !TypeHandler::fits(left.type, *constant)) {
                    if (!unreachableEvaluation_) {
                        throw error(token, "Integer overflow");
                    }
                    constant.reset();
                }
            }
        }
        if (left.floatingConstant && right.floatingConstant) {
            double a = *left.floatingConstant;
            double b = *right.floatingConstant;
            if (comparison) {
                if (op == "==") { constant = a == b; }
                else if (op == "!=") { constant = a != b; }
                else if (op == "<") { constant = a < b; }
                else if (op == ">") { constant = a > b; }
                else if (op == "<=") { constant = a <= b; }
                else if (op == ">=") { constant = a >= b; }
            }
            else {
                if (op == "+") { floatingConstant = a + b; }
                else if (op == "-") { floatingConstant = a - b; }
                else if (op == "*") { floatingConstant = a * b; }
                else if (op == "/") { floatingConstant = a / b; }
                else if (op == "%") { floatingConstant = std::fmod(a, b); }
                if (floatingConstant && left.type == ValueType::Float) {
                    floatingConstant = static_cast<float>(*floatingConstant);
                }
                if (floatingConstant && !std::isfinite(*floatingConstant)) {
                    throw error(token, "Floating point overflow");
                }
            }
        }
        if (foldingConstants_) {
            if (constant) {
                if (comparison) {
                    return {ValueType::Bool, constant->str(), constant};
                }
                return {left.type, constant->str(), constant};
            }
            if (floatingConstant) {
                Value result{left.type, floatingOperand(*floatingConstant, left.type)};
                result.floatingConstant = floatingConstant;
                return result;
            }
            throw error(token, "Expected constant expression");
        }
        std::string irType = scalarType(left.type);
        if (integer && !comparison && (op == "+" || op == "-" || op == "*") && !constant) {
            std::string operation = "add";
            if (op == "-") { operation = "sub"; }
            else if (op == "*") { operation = "mul"; }
            return checkedArithmetic(token, operation, left, right);
        }
        if (integer && (op == "/" || op == "%")) {
            const auto& type = TypeHandler::get(left.type);
            needsTrap_ = true;
            std::string zero = registerName();
            output_ << "    " << zero << " = icmp eq " << irType << " " << right.operand << ", 0\n";
            std::string invalid = zero;
            if (type.isSigned) {
                BigInteger minimum = -BigInteger::power(2, static_cast<long long>(type.bits) - 1);
                std::string low = registerName();
                std::string negative = registerName();
                std::string overflow = registerName();
                invalid = registerName();
                output_ << "    " << low << " = icmp eq " << irType << " " << left.operand << ", " << minimum.str() << "\n";
                output_ << "    " << negative << " = icmp eq " << irType << " " << right.operand << ", -1\n";
                output_ << "    " << overflow << " = and i1 " << low << ", " << negative << "\n";
                output_ << "    " << invalid << " = or i1 " << zero << ", " << overflow << "\n";
            }
            std::string trap = blockName();
            std::string valid = blockName();
            output_ << "    br i1 " << invalid << ", label %" << trap << ", label %" << valid << "\n";
            startBlock(trap);
            output_ << "    call void @llvm.trap()\n    unreachable\n";
            startBlock(valid);
        }
        std::string instruction;
        if (comparison) {
            std::string predicate;
            if (op == "==") { predicate = "eq"; }
            else if (op == "!=") { predicate = "ne"; }
            else if (op == "<") { predicate = "lt"; }
            else if (op == ">") { predicate = "gt"; }
            else if (op == "<=") { predicate = "le"; }
            else if (op == ">=") { predicate = "ge"; }
            if (floating) {
                instruction = "fcmp ";
                if (op == "!=") { instruction += "u"; }
                else { instruction += "o"; }
                instruction += predicate;
            }
            else {
                instruction = "icmp ";
                if (op != "==" && op != "!=") {
                    if (TypeHandler::get(left.type).isSigned) { instruction += "s"; }
                    else { instruction += "u"; }
                }
                instruction += predicate;
            }
        }
        else {
            if (op == "+") { instruction = "add"; }
            else if (op == "-") { instruction = "sub"; }
            else if (op == "*") { instruction = "mul"; }
            else if (op == "/") { instruction = "div"; }
            else if (op == "%") { instruction = "rem"; }
            else { throw error(token, "Invalid binary operator"); }
            if (floating) {
                instruction = "f" + instruction;
            }
            else if (op == "/" || op == "%") {
                if (TypeHandler::get(left.type).isSigned) { instruction = "s" + instruction; }
                else { instruction = "u" + instruction; }
            }
        }
        std::string result = registerName();
        output_ << "    " << result << " = " << instruction << " " << irType << " " << left.operand << ", " << right.operand << "\n";
        Value value{comparison ? ValueType::Bool : left.type, result, constant};
        value.floatingConstant = floatingConstant;
        return value;
    }
};

class Backend {
public:
    void compile(const std::string& ir, const std::filesystem::path& irPath,
                 const std::filesystem::path& executablePath,
                 const std::optional<std::filesystem::path>& sourcePath = std::nullopt) const {
        if (sameFile(irPath, executablePath) ||
            (sourcePath && (sameFile(*sourcePath, irPath) || sameFile(*sourcePath, executablePath)))) {
            throw std::invalid_argument("Input and output paths must not refer to the same file");
        }

        std::ofstream output(irPath, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw std::runtime_error("Could not create LLVM IR file");
        }
        output.write(ir.data(), static_cast<std::streamsize>(ir.size()));
        output.close();
        if (!output) {
            throw std::runtime_error("Could not write LLVM IR file");
        }

        const auto absoluteIR = std::filesystem::absolute(irPath);
        const auto absoluteExecutable = std::filesystem::absolute(executablePath);
        wchar_t tempName[MAX_PATH];
        if (!GetTempFileNameW(absoluteExecutable.parent_path().c_str(), L"c4r", 0, tempName)) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not create temporary output file");
        }
        TemporaryFile temporary{std::filesystem::path(tempName)};
        if (!DeleteFileW(temporary.path.c_str())) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not prepare temporary output file");
        }

        const auto clang = clangPath();
        if (!std::filesystem::is_regular_file(clang)) {
            throw std::runtime_error("Error: Clang was not found in the C4R toolchain.\nNote: Run setup.ps1 to install the required toolchain.");
        }
        std::wstring command = quote(clang.native()) + L" " + quote(absoluteIR.native()) + L" -fuse-ld=lld -o " + quote(temporary.path.native());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(clang.c_str(), command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not start clang at " + clang.string());
        }
        Handle processHandle{process.hProcess};
        Handle threadHandle{process.hThread};
        if (WaitForSingleObject(processHandle.value, INFINITE) != WAIT_OBJECT_0) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not wait for clang");
        }
        DWORD exitCode = 0;
        if (!GetExitCodeProcess(processHandle.value, &exitCode)) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not read clang exit code");
        }
        if (exitCode != 0) {
            throw std::runtime_error("Clang failed with exit code " + std::to_string(exitCode));
        }
        if (!std::filesystem::is_regular_file(temporary.path) || std::filesystem::file_size(temporary.path) == 0) {
            throw std::runtime_error("Clang did not produce an executable");
        }
        if (!MoveFileExW(temporary.path.c_str(), absoluteExecutable.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not install executable");
        }
    }

private:
    struct Handle {
        HANDLE value;
        ~Handle() { CloseHandle(value); }
    };

    struct TemporaryFile {
        std::filesystem::path path;
        ~TemporaryFile() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    };

    static std::filesystem::path clangPath() {
        std::vector<wchar_t> buffer(512);
        DWORD length = 0;
        for (;;) {
            length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (length == 0) {
                throw std::system_error(GetLastError(), std::system_category(), "Could not locate C4R executable");
            }
            if (length < buffer.size()) {
                break;
            }
            buffer.resize(buffer.size() * 2);
        }
        auto root = std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
        for (int i = 0; i < 4; ++i) {
            root = root.parent_path();
        }
        return root / "toolchain" / "llvm" / "bin" / "clang.exe";
    }

    static bool sameFile(const std::filesystem::path& first, const std::filesystem::path& second) {
        std::error_code error;
        bool equivalent = std::filesystem::equivalent(first, second, error);
        if (!error && equivalent) {
            return true;
        }
        const auto left = std::filesystem::weakly_canonical(first).native();
        const auto right = std::filesystem::weakly_canonical(second).native();
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

    static std::wstring quote(const std::wstring& argument) {
        std::wstring result = L"\"";
        std::size_t slashes = 0;
        for (wchar_t character : argument) {
            if (character == L'\\') {
                ++slashes;
                continue;
            }
            if (character == L'"') {
                result.append(slashes * 2 + 1, L'\\');
            }
            else {
                result.append(slashes, L'\\');
            }
            slashes = 0;
            result += character;
        }
        result.append(slashes * 2, L'\\');
        result += L'"';
        return result;
    }
};

} // namespace c4r

int main(int argc, char* argv[]) {
    try {
        std::filesystem::path inputPath;
        std::filesystem::path executablePath;
        for (int i = 1; i < argc; ++i) {
            std::string_view argument = argv[i];
            if (argument == "-o") {
                if (!executablePath.empty() || i + 1 >= argc || argv[i + 1][0] == '-' || argv[i + 1][0] == '\0') {
                    throw std::invalid_argument("Usage: c4r input.c4r [-o output.exe]");
                }
                executablePath = argv[++i];
            }
            else if (argument.empty() || argument.front() == '-' || !inputPath.empty()) {
                throw std::invalid_argument("Usage: c4r input.c4r [-o output.exe]");
            }
            else {
                inputPath = argument;
            }
        }
        if (inputPath.empty()) {
            throw std::invalid_argument("Usage: c4r input.c4r [-o output.exe]");
        }
        if (executablePath.empty()) {
            executablePath = inputPath;
            executablePath.replace_extension(".exe");
        }
        if (!std::filesystem::is_regular_file(inputPath)) {
            throw std::runtime_error("Input file does not exist or is not a regular file");
        }
        std::ifstream input(inputPath, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Could not open input file");
        }
        std::string source;
        std::array<char, 4096> buffer;
        while (input.read(buffer.data(), buffer.size()) || input.gcount() > 0) {
            source.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
        }
        if (input.bad() || !input.eof()) {
            throw std::runtime_error("Could not read input file");
        }
        c4r::Lexer lexer(source);
        c4r::Parser parser(lexer.tokenize());
        auto program = parser.parse();
        c4r::Assembler assembler;
        struct TemporaryIR {
            std::filesystem::path directory;
            ~TemporaryIR() {
                std::error_code ignored;
                if (!directory.empty()) {
                    std::filesystem::remove(directory / "output.ll", ignored);
                    std::filesystem::remove(directory, ignored);
                }
            }
        } temporaryIR;
        const auto tempDirectory = std::filesystem::temp_directory_path();
        for (unsigned int i = 0; i < 10000; ++i) {
            auto candidate = tempDirectory / ("c4r-" + std::to_string(i));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                temporaryIR.directory = std::move(candidate);
                break;
            }
            if (error) {
                throw std::system_error(error, "Could not create temporary directory");
            }
        }
        if (temporaryIR.directory.empty()) {
            throw std::runtime_error("Could not create temporary directory");
        }
        c4r::Backend backend;
        backend.compile(assembler.assemble(*program), temporaryIR.directory / "output.ll", executablePath, inputPath);
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
