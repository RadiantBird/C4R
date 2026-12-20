#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#define NOMINMAX
#include <windows.h>

namespace c4r {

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

enum class NodeType {
    Program,
    VariableDeclaration,
    BinaryExpression,
    IntegerLiteral,
    Identifier
};

struct ASTNode {
    NodeType type;
    Token token;
    std::vector<std::unique_ptr<ASTNode>> children;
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
            program->children.push_back(parseDeclaration());
        }
        return program;
    }

private:
    std::vector<Token> tokens_;
    std::size_t position_ = 0;

    const Token& current() const { return tokens_[position_]; }

    static std::unique_ptr<ASTNode> makeNode(NodeType type, const Token& token) {
        return std::make_unique<ASTNode>(type, token, std::vector<std::unique_ptr<ASTNode>>{});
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

    std::unique_ptr<ASTNode> parseDeclaration() {
        consume(Keyword, "int", "Expected 'int'");
        Token name = consume(Identifier, "", "Expected identifier");
        consume(Operator, "=", "Expected '='");
        auto declaration = makeNode(NodeType::VariableDeclaration, name);
        declaration->children.push_back(parseExpression());
        consume(Punctuation, ";", "Expected ';'");
        return declaration;
    }

    std::unique_ptr<ASTNode> parseExpression() {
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
        auto left = parsePrimary();
        while (current().type == Operator && (current().text == "*" || current().text == "/")) {
            Token op = tokens_[position_++];
            auto expression = makeNode(NodeType::BinaryExpression, op);
            expression->children.push_back(std::move(left));
            expression->children.push_back(parsePrimary());
            left = std::move(expression);
        }
        return left;
    }

    std::unique_ptr<ASTNode> parsePrimary() {
        if (current().type == Integer) {
            return makeNode(NodeType::IntegerLiteral, tokens_[position_++]);
        }
        if (current().type == Identifier) {
            return makeNode(NodeType::Identifier, tokens_[position_++]);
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
        if (program.type != NodeType::Program) {
            throw std::invalid_argument("Expected program node");
        }
        output_.str("");
        output_.clear();
        variables_.clear();
        nextRegister_ = 0;
        output_ << "define i32 @main() {\nentry:\n";
        for (const auto& declaration : program.children) {
            emitDeclaration(*declaration);
        }
        output_ << "    ret i32 0\n}\n";
        return output_.str();
    }

private:
    std::ostringstream output_;
    std::unordered_map<std::string, std::string> variables_;
    std::size_t nextRegister_ = 0;

    static std::runtime_error error(const Token& token, const std::string& message) {
        return std::runtime_error(message + " at " + std::to_string(token.line) + ":" + std::to_string(token.column));
    }

    void emitDeclaration(const ASTNode& node) {
        if (node.type != NodeType::VariableDeclaration || node.children.size() != 1) {
            throw error(node.token, "Invalid declaration");
        }
        if (variables_.contains(node.token.text)) {
            throw error(node.token, "Duplicate declaration '" + node.token.text + "'");
        }
        std::string value = emitExpression(*node.children[0]);
        variables_.emplace(node.token.text, std::move(value));
    }

    std::string emitExpression(const ASTNode& node) {
        if (node.type == NodeType::IntegerLiteral) {
            return node.token.text;
        }
        if (node.type == NodeType::Identifier) {
            auto found = variables_.find(node.token.text);
            if (found == variables_.end()) {
                throw error(node.token, "Undeclared identifier '" + node.token.text + "'");
            }
            return found->second;
        }
        if (node.type != NodeType::BinaryExpression || node.children.size() != 2) {
            throw error(node.token, "Invalid expression");
        }
        std::string instruction;
        if (node.token.text == "+") {
            instruction = "add";
        }
        else if (node.token.text == "-") {
            instruction = "sub";
        }
        else if (node.token.text == "*") {
            instruction = "mul";
        }
        else if (node.token.text == "/") {
            instruction = "sdiv";
        }
        else {
            throw error(node.token, "Invalid binary operator");
        }
        std::string left = emitExpression(*node.children[0]);
        std::string right = emitExpression(*node.children[1]);
        std::string result = "%v" + std::to_string(nextRegister_++);
        output_ << "    " << result << " = " << instruction << " i32 " << left << ", " << right << "\n";
        return result;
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
