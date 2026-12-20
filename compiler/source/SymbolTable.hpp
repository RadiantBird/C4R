#pragma once

#include "Token.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace c4r {

struct ASTNode;

enum class SymbolKind {
    Function,
    Variable,
    Type
};

struct Symbol {
    SymbolKind kind;
    const ASTNode* declaration;
    std::string irName;
};

struct NamespaceScope {
    std::string name;
    NamespaceScope* parent = nullptr;
    std::unordered_map<std::string, std::unique_ptr<NamespaceScope>> namespaces;
    std::unordered_map<std::string, Symbol> symbols;
};

class SymbolTable {
public:
    void clear();
    NamespaceScope& root();
    NamespaceScope* declareNamespace(NamespaceScope& scope, const Token& name);
    const Symbol* declare(NamespaceScope& scope, const Token& name, SymbolKind kind, const ASTNode& declaration);
    const Symbol* lookup(const NamespaceScope& scope, const std::vector<Token>& qualifiers, const Token& name) const;

private:
    NamespaceScope root_;
    static std::string irName(const NamespaceScope& scope, const std::string& name);
};

} // namespace c4r
