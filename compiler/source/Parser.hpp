#pragma once

#include "AST.hpp"
#include <string>
#include <vector>

namespace c4r {

class Parser {
public:
    explicit Parser(std::vector<Token> tokens, std::vector<std::string> visibleTypeNames = {});

    std::unique_ptr<ASTNode> parse();
    static std::unique_ptr<ASTNode> parseEmbeddedExpression(std::string source);
    static std::vector<std::string> importedPaths(const std::vector<Token>& tokens);

private:
    std::vector<Token> tokens_;
    std::vector<std::string> typeNames_;
    std::vector<std::string> declaredTypeNames_;
    std::size_t position_ = 0;

    const Token& current() const;

    static std::unique_ptr<ASTNode> makeNode(NodeType type, const Token& token);

    [[noreturn]] void error(const std::string& message) const;

    Token consume(TokenType type, std::string_view text, const std::string& message);

    std::unique_ptr<ASTNode> parseImport();
    std::unique_ptr<ASTNode> parseStatement();
    std::unique_ptr<ASTNode> parseNamespaceMember();
    std::unique_ptr<ASTNode> parseNamespace();
    std::unique_ptr<ASTNode> parseScopedMember(AccessLevel& access, const Token* owner);
    std::unique_ptr<ASTNode> parseTypeDefinition();
    std::unique_ptr<ASTNode> parseEnumDefinition();
    std::unique_ptr<ASTNode> parseObjectMember(const Token& owner);
    AccessLevel parseAccess();
    std::unique_ptr<ASTNode> parseName();
    std::size_t closingBrace(std::size_t opening) const;

    std::unique_ptr<ASTNode> parseBlock();

    std::unique_ptr<ASTNode> parseIf(bool expression);
    std::unique_ptr<ASTNode> parseStaticIf();
    bool nextIsStaticIf() const;

    std::unique_ptr<ASTNode> parseDeclaration(bool field = false);

    std::unique_ptr<ASTNode> parseFunction(std::shared_ptr<TypeInfo> type, const Token& name, NodeType kind, bool externalC = false);

    std::shared_ptr<TypeInfo> parseType();
    std::shared_ptr<TypeInfo> parseTypeAtom();
    static void appendNode(ASTNode& parent, std::unique_ptr<ASTNode> node);

    std::unique_ptr<ASTNode> parseInitializer();

    std::unique_ptr<ASTNode> parseIndexes(std::unique_ptr<ASTNode> base);

    std::unique_ptr<ASTNode> parseCall(std::unique_ptr<ASTNode> base);

    std::unique_ptr<ASTNode> parseExpression();

    std::unique_ptr<ASTNode> parseComparison();
    std::unique_ptr<ASTNode> parseBitAnd();

    std::unique_ptr<ASTNode> parseSum();

    std::unique_ptr<ASTNode> parseTerm();

    std::unique_ptr<ASTNode> parseUnary();

    std::unique_ptr<ASTNode> parsePrimary();
};

} // namespace c4r
