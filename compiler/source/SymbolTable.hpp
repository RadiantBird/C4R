#pragma once

#include "AST.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace c4r {

struct ASTNode;
struct NamespaceScope;

enum class SymbolKind {
    Function,
    Variable,
    Type,
    EnumMember
};

struct Symbol {
    SymbolKind kind;
    const ASTNode* declaration;
    std::string irName;
    AccessLevel access = AccessLevel::Public;
    NamespaceScope* owner = nullptr;
};

struct NamespaceScope {
    std::string name;
    NamespaceScope* parent = nullptr;
    AccessLevel access = AccessLevel::Public;
    const ASTNode* declaration = nullptr;
    std::unordered_map<std::string, AccessLevel> accessRules;
    std::unordered_map<std::string, std::unique_ptr<NamespaceScope>> namespaces;
    std::unordered_map<std::string, Symbol> symbols;
};

class SymbolTable {
public:
    void clear();
    NamespaceScope& root();
    NamespaceScope* declareNamespace(NamespaceScope& scope, const Token& name, AccessLevel access = AccessLevel::Public);
    NamespaceScope* declareType(NamespaceScope& scope, const ASTNode& declaration);
    const Symbol* declare(NamespaceScope& scope, const Token& name, SymbolKind kind, const ASTNode& declaration);
    const Symbol* lookup(const NamespaceScope& scope, const std::vector<Token>& qualifiers, const Token& name) const;
    bool accessible(const Symbol& symbol, const NamespaceScope& requester) const;

private:
    NamespaceScope root_;
    static std::string irName(const NamespaceScope& scope, const std::string& name);
    bool allows(const NamespaceScope& owner, AccessLevel access, const NamespaceScope& requester) const;
};

} // namespace c4r
