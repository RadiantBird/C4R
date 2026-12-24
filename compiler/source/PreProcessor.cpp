#include "PreProcessor.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace c4r {

namespace {

struct Macro {
    std::string name;
    std::vector<std::string> parameters;
    std::string replacement;
    bool functionLike = false;
};

class Processor {
public:
    Processor(std::string_view source, std::string sourcePath)
        : source_(source), sourcePath_(std::move(sourcePath)) {}

    std::string run() {
        const std::string withoutDirectives = collectDefinitions();
        reset(withoutDirectives);
        return expandSource();
    }

    bool noStd() const {
        return noStd_;
    }

private:
    std::string_view source_;
    std::string sourcePath_;
    std::size_t position_ = 0;
    std::size_t line_ = 1;
    std::size_t column_ = 1;
    std::unordered_map<std::string, Macro> macros_;
    std::unordered_set<std::string> expanding_;
    bool noStd_ = false;

    void reset(std::string_view source) {
        source_ = source;
        position_ = 0;
        line_ = 1;
        column_ = 1;
    }

    [[noreturn]] void error(const std::string& message) const {
        throw std::runtime_error(message + " at " + sourcePath_ + ":" +
                                 std::to_string(line_) + ":" + std::to_string(column_));
    }

    [[noreturn]] void errorAt(const std::string& message, std::size_t line, std::size_t column) const {
        throw std::runtime_error(message + " at " + sourcePath_ + ":" +
                                 std::to_string(line) + ":" + std::to_string(column));
    }

    bool atEnd() const {
        return position_ >= source_.size();
    }

    char peek(std::size_t offset = 0) const {
        if (position_ + offset >= source_.size()) {
            return '\0';
        }
        return source_[position_ + offset];
    }

    void advance() {
        if (atEnd()) {
            return;
        }
        if (source_[position_] == '\r' && peek(1) == '\n') {
            position_ += 2;
            ++line_;
            column_ = 1;
            return;
        }
        if (source_[position_] == '\n' || source_[position_] == '\r') {
            ++position_;
            ++line_;
            column_ = 1;
            return;
        }
        ++position_;
        ++column_;
    }

    static bool isLetter(char value) {
        return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') || value == '_';
    }

    static bool isDigit(char value) {
        return value >= '0' && value <= '9';
    }

    static bool isIdentifierStart(char value) {
        return isLetter(value);
    }

    static bool isIdentifierPart(char value) {
        return isLetter(value) || isDigit(value);
    }

    static bool isHorizontalSpace(char value) {
        return value == ' ' || value == '\t' || value == '\v' || value == '\f';
    }

    static bool isNewline(char value) {
        return value == '\n' || value == '\r';
    }

    void skipHorizontalSpace() {
        while (!atEnd() && isHorizontalSpace(peek())) {
            advance();
        }
    }

    std::string readIdentifier() {
        if (!isIdentifierStart(peek())) {
            error("Expected identifier");
        }
        const std::size_t start = position_;
        advance();
        while (isIdentifierPart(peek())) {
            advance();
        }
        return std::string(source_.substr(start, position_ - start));
    }

    void copyNewline(std::string& output) {
        if (peek() == '\r' && peek(1) == '\n') {
            output += "\r\n";
            advance();
            return;
        }
        output.push_back(peek());
        advance();
    }

    void copyLineComment(std::string& output) {
        while (!atEnd() && !isNewline(peek())) {
            output.push_back(peek());
            advance();
        }
    }

    void copyBlockComment(std::string& output) {
        const std::size_t startLine = line_;
        const std::size_t startColumn = column_;
        output.push_back(peek());
        advance();
        output.push_back(peek());
        advance();
        while (!atEnd() && !(peek() == '*' && peek(1) == '/')) {
            if (isNewline(peek())) {
                copyNewline(output);
            }
            else {
                output.push_back(peek());
                advance();
            }
        }
        if (atEnd()) {
            errorAt("Unterminated block comment", startLine, startColumn);
        }
        output.push_back(peek());
        advance();
        output.push_back(peek());
        advance();
    }

    void copyQuoted(std::string& output, char quote) {
        const std::size_t startLine = line_;
        const std::size_t startColumn = column_;
        output.push_back(peek());
        advance();
        bool escaped = false;
        while (!atEnd()) {
            const char current = peek();
            if (!escaped && current == quote) {
                output.push_back(current);
                advance();
                return;
            }
            if (!escaped && isNewline(current)) {
                break;
            }
            output.push_back(current);
            if (!escaped && current == '\\') {
                escaped = true;
            }
            else {
                escaped = false;
            }
            advance();
        }
        errorAt("Unterminated literal", startLine, startColumn);
    }

    std::string collectDefinitions() {
        std::string output;
        bool lineStart = true;
        while (!atEnd()) {
            if (lineStart) {
                const std::size_t indentStart = position_;
                skipHorizontalSpace();
                if (peek() == '#') {
                    output += parseDirective();
                    output.push_back('\n');
                    lineStart = true;
                    continue;
                }
                output.append(source_.substr(indentStart, position_ - indentStart));
                lineStart = false;
                if (atEnd()) {
                    break;
                }
            }
            if (peek() == '/' && peek(1) == '/') {
                copyLineComment(output);
                continue;
            }
            if (peek() == '/' && peek(1) == '*') {
                copyBlockComment(output);
                lineStart = false;
                continue;
            }
            if ((peek() == 'c' || peek() == 'f') && peek(1) == '"') {
                output.push_back(peek());
                advance();
                copyQuoted(output, '"');
                lineStart = false;
                continue;
            }
            if (peek() == '"' || peek() == '\'') {
                copyQuoted(output, peek());
                lineStart = false;
                continue;
            }
            if (isNewline(peek())) {
                copyNewline(output);
                lineStart = true;
                continue;
            }
            output.push_back(peek());
            advance();
            lineStart = false;
        }
        return output;
    }

    void finishDirective(const std::string& unexpectedMessage) {
        skipHorizontalSpace();
        if (peek() == '/' && peek(1) == '/') {
            while (!atEnd() && !isNewline(peek())) {
                advance();
            }
        }
        if (!atEnd() && !isNewline(peek())) {
            error(unexpectedMessage);
        }
        if (!atEnd()) {
            advance();
        }
    }

    std::string readDiagnosticLiteral() {
        skipHorizontalSpace();
        std::string literal;
        if (peek() == 'c' && peek(1) == '"') {
            literal.push_back('c');
            advance();
        }
        if (peek() != '"') {
            error("Expected string literal");
        }
        copyQuoted(literal, '"');
        return literal;
    }

    std::string parseDirective() {
        const std::size_t startLine = line_;
        const std::size_t startColumn = column_;
        advance();
        skipHorizontalSpace();
        if (!isIdentifierStart(peek())) {
            errorAt("Expected preprocessor directive", startLine, startColumn);
        }
        const std::string directive = readIdentifier();
        if (directive == "define") {
            parseDefine(startLine, startColumn);
            finishDirective("Unexpected text after macro definition");
            return "";
        }
        if (directive == "pragma") {
            skipHorizontalSpace();
            if (!isIdentifierStart(peek())) {
                error("Expected pragma name");
            }
            const std::string pragma = readIdentifier();
            if (pragma != "NO_STD") {
                errorAt("Unknown pragma '" + pragma + "'", startLine, startColumn);
            }
            noStd_ = true;
            finishDirective("Unexpected text after pragma");
            return "";
        }
        if (directive == "error" || directive == "warning") {
            const std::string literal = readDiagnosticLiteral();
            skipHorizontalSpace();
            if (peek() == ';') {
                advance();
            }
            finishDirective("Unexpected text after diagnostic directive");
            return directive + "(" + literal + ");";
        }
        errorAt("Unsupported preprocessor directive '#" + directive + "'", startLine, startColumn);
    }

    void parseDefine(std::size_t startLine, std::size_t startColumn) {
        skipHorizontalSpace();
        if (!isIdentifierStart(peek())) {
            errorAt("Expected macro name", startLine, startColumn);
        }
        Macro macro;
        macro.name = readIdentifier();
        if (macros_.contains(macro.name)) {
            errorAt("Redefinition of macro '" + macro.name + "'", startLine, startColumn);
        }
        if (peek() == '(') {
            macro.functionLike = true;
            parseParameters(macro);
        }
        skipHorizontalSpace();
        macro.replacement = readReplacement();
        macros_.emplace(macro.name, std::move(macro));
    }

    void parseParameters(Macro& macro) {
        advance();
        skipHorizontalSpace();
        if (peek() == ')') {
            advance();
            return;
        }
        while (true) {
            skipHorizontalSpace();
            if (!isIdentifierStart(peek())) {
                error("Expected macro parameter");
            }
            const std::string parameter = readIdentifier();
            for (const std::string& existing : macro.parameters) {
                if (existing == parameter) {
                    error("Duplicate macro parameter '" + parameter + "'");
                }
            }
            macro.parameters.push_back(parameter);
            skipHorizontalSpace();
            if (peek() == ')') {
                advance();
                return;
            }
            if (peek() != ',') {
                error("Expected ',' or ')' in macro parameter list");
            }
            advance();
        }
    }

    std::string readReplacement() {
        std::string replacement;
        while (!atEnd() && !isNewline(peek())) {
            if (peek() == '/' && peek(1) == '/') {
                break;
            }
            if (peek() == '/' && peek(1) == '*') {
                copyBlockComment(replacement);
                continue;
            }
            if ((peek() == 'c' || peek() == 'f') && peek(1) == '"') {
                replacement.push_back(peek());
                advance();
                copyQuoted(replacement, '"');
                continue;
            }
            if (peek() == '"' || peek() == '\'') {
                copyQuoted(replacement, peek());
                continue;
            }
            replacement.push_back(peek());
            advance();
        }
        while (!replacement.empty() && isHorizontalSpace(replacement.back())) {
            replacement.pop_back();
        }
        return replacement;
    }

    std::string expandSource() {
        std::string output;
        while (!atEnd()) {
            if (peek() == '/' && peek(1) == '/') {
                copyLineComment(output);
                continue;
            }
            if (peek() == '/' && peek(1) == '*') {
                copyBlockComment(output);
                continue;
            }
            if (peek() == 'f' && peek(1) == '"') {
                output.push_back(peek());
                advance();
                expandFormatString(output);
                continue;
            }
            if ((peek() == 'c' && peek(1) == '"') || peek() == '"' || peek() == '\'') {
                if (peek() == 'c') {
                    output.push_back(peek());
                    advance();
                    copyQuoted(output, '"');
                }
                else {
                    copyQuoted(output, peek());
                }
                continue;
            }
            if (isIdentifierStart(peek())) {
                const std::size_t startLine = line_;
                const std::size_t startColumn = column_;
                const std::string name = readIdentifier();
                output += expandIdentifier(name, startLine, startColumn);
                continue;
            }
            if (isNewline(peek())) {
                copyNewline(output);
                continue;
            }
            output.push_back(peek());
            advance();
        }
        return output;
    }

    std::string expandText(std::string_view text) {
        Processor nested(text, sourcePath_);
        nested.macros_ = macros_;
        nested.expanding_ = expanding_;
        const std::string output = nested.expandSource();
        expanding_ = nested.expanding_;
        return output;
    }

    void expandFormatString(std::string& output) {
        const std::size_t startLine = line_;
        const std::size_t startColumn = column_;
        output.push_back(peek());
        advance();
        bool escaped = false;
        while (!atEnd()) {
            const char current = peek();
            if (!escaped && current == '"') {
                output.push_back(current);
                advance();
                return;
            }
            if (!escaped && isNewline(current)) {
                break;
            }
            if (!escaped && current == '{' && peek(1) == '{') {
                output += "{{";
                advance();
                advance();
                continue;
            }
            if (!escaped && current == '}' && peek(1) == '}') {
                output += "}}";
                advance();
                advance();
                continue;
            }
            if (!escaped && current == '{') {
                output.push_back(current);
                advance();
                output += expandFormatExpression();
                continue;
            }
            output.push_back(current);
            if (!escaped && current == '\\') {
                escaped = true;
            }
            else {
                escaped = false;
            }
            advance();
        }
        errorAt("Unterminated literal", startLine, startColumn);
    }

    std::string expandFormatExpression() {
        const std::size_t startLine = line_;
        const std::size_t startColumn = column_;
        std::string expression;
        std::size_t depth = 1;
        char quote = 0;
        bool escaped = false;
        while (!atEnd() && depth != 0) {
            const char current = peek();
            if (quote != 0) {
                expression.push_back(current);
                if (!escaped && current == quote) {
                    quote = 0;
                }
                if (!escaped && current == '\\') {
                    escaped = true;
                }
                else {
                    escaped = false;
                }
                advance();
                continue;
            }
            if (current == '"' || current == '\'') {
                quote = current;
                expression.push_back(current);
                advance();
                continue;
            }
            if (current == '{') {
                ++depth;
            }
            else if (current == '}') {
                --depth;
                if (depth == 0) {
                    break;
                }
            }
            expression.push_back(current);
            advance();
        }
        if (depth != 0) {
            errorAt("Unclosed format expression", startLine, startColumn);
        }
        const std::string expanded = expandText(expression);
        if (peek() != '}') {
            errorAt("Unclosed format expression", startLine, startColumn);
        }
        std::string result = expanded;
        result.push_back('}');
        advance();
        return result;
    }

    std::string expandIdentifier(const std::string& name, std::size_t startLine, std::size_t startColumn) {
        auto found = macros_.find(name);
        if (found == macros_.end()) {
            return name;
        }
        if (expanding_.contains(name)) {
            errorAt("Circular macro expansion of '" + name + "'", startLine, startColumn);
        }
        const Macro& macro = found->second;
        if (!macro.functionLike) {
            expanding_.insert(name);
            const std::string expanded = expandText(macro.replacement);
            expanding_.erase(name);
            return expanded;
        }
        const std::size_t savedPosition = position_;
        const std::size_t savedLine = line_;
        const std::size_t savedColumn = column_;
        skipHorizontalSpace();
        while (!atEnd() && isNewline(peek())) {
            advance();
            skipHorizontalSpace();
        }
        if (peek() != '(') {
            position_ = savedPosition;
            line_ = savedLine;
            column_ = savedColumn;
            return name;
        }
        std::vector<std::string> arguments = parseArguments();
        if (arguments.size() != macro.parameters.size()) {
            errorAt("Macro '" + name + "' expects " + std::to_string(macro.parameters.size()) + " argument(s)",
                    startLine, startColumn);
        }
        for (std::string& argument : arguments) {
            argument = expandText(argument);
        }
        expanding_.insert(name);
        const std::string substituted = substituteParameters(macro, arguments);
        const std::string expanded = expandText(substituted);
        expanding_.erase(name);
        return expanded;
    }

    std::vector<std::string> parseArguments() {
        advance();
        std::vector<std::string> arguments;
        skipHorizontalSpace();
        if (peek() == ')') {
            advance();
            return arguments;
        }
        while (true) {
            arguments.push_back(readArgument());
            skipHorizontalSpace();
            if (peek() == ')') {
                advance();
                return arguments;
            }
            if (peek() != ',') {
                error("Expected ',' or ')' in macro argument list");
            }
            advance();
        }
    }

    std::string readArgument() {
        std::string argument;
        std::size_t depth = 0;
        while (!atEnd()) {
            if (peek() == '/' && peek(1) == '/') {
                copyLineComment(argument);
                continue;
            }
            if (peek() == '/' && peek(1) == '*') {
                copyBlockComment(argument);
                continue;
            }
            if ((peek() == 'c' || peek() == 'f') && peek(1) == '"') {
                argument.push_back(peek());
                advance();
                copyQuoted(argument, '"');
                continue;
            }
            if (peek() == '"' || peek() == '\'') {
                copyQuoted(argument, peek());
                continue;
            }
            if (peek() == '(') {
                ++depth;
                argument.push_back(peek());
                advance();
                continue;
            }
            if (peek() == ')') {
                if (depth == 0) {
                    break;
                }
                --depth;
                argument.push_back(peek());
                advance();
                continue;
            }
            if (peek() == ',' && depth == 0) {
                break;
            }
            if (isNewline(peek())) {
                copyNewline(argument);
                continue;
            }
            argument.push_back(peek());
            advance();
        }
        while (!argument.empty() && (isHorizontalSpace(argument.back()) || isNewline(argument.back()))) {
            argument.pop_back();
        }
        std::size_t start = 0;
        while (start < argument.size() && (isHorizontalSpace(argument[start]) || isNewline(argument[start]))) {
            ++start;
        }
        return argument.substr(start);
    }

    std::string substituteParameters(const Macro& macro, const std::vector<std::string>& arguments) const {
        Processor nested(macro.replacement, sourcePath_);
        std::string output;
        while (!nested.atEnd()) {
            if (nested.peek() == '/' && nested.peek(1) == '/') {
                nested.copyLineComment(output);
                continue;
            }
            if (nested.peek() == '/' && nested.peek(1) == '*') {
                nested.copyBlockComment(output);
                continue;
            }
            if ((nested.peek() == 'c' || nested.peek() == 'f') && nested.peek(1) == '"') {
                output.push_back(nested.peek());
                nested.advance();
                nested.copyQuoted(output, '"');
                continue;
            }
            if (nested.peek() == '"' || nested.peek() == '\'') {
                nested.copyQuoted(output, nested.peek());
                continue;
            }
            if (isIdentifierStart(nested.peek())) {
                const std::string name = nested.readIdentifier();
                bool replaced = false;
                for (std::size_t i = 0; i < macro.parameters.size(); ++i) {
                    if (macro.parameters[i] == name) {
                        output += arguments[i];
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) {
                    output += name;
                }
                continue;
            }
            if (isNewline(nested.peek())) {
                nested.copyNewline(output);
                continue;
            }
            output.push_back(nested.peek());
            nested.advance();
        }
        return output;
    }
};

} // namespace

PreprocessResult PreProcessor::process(std::string_view source, std::string sourcePath) const {
    Processor processor(source, std::move(sourcePath));
    PreprocessResult result;
    result.source = processor.run();
    result.noStd = processor.noStd();
    return result;
}

} // namespace c4r
