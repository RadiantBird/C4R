#include "SymbolTable.hpp"

namespace c4r {

void SymbolTable::clear() {
    root_ = {};
}

NamespaceScope& SymbolTable::root() {
    return root_;
}

NamespaceScope* SymbolTable::declareNamespace(NamespaceScope& scope, const Token& name, AccessLevel access) {
    if (scope.symbols.contains(name.text)) {
        return nullptr;
    }
    auto& child = scope.namespaces[name.text];
    if (!child) {
        child = std::make_unique<NamespaceScope>();
        child->name = name.text;
        child->parent = &scope;
        child->access = access;
    }
    return child.get();
}

NamespaceScope* SymbolTable::declareType(NamespaceScope& scope, const ASTNode& declaration) {
    if (!declare(scope, declaration.token, SymbolKind::Type, declaration)) {
        return nullptr;
    }
    auto child = std::make_unique<NamespaceScope>();
    child->name = declaration.token.text;
    child->parent = &scope;
    child->access = declaration.access;
    child->declaration = &declaration;
    auto result = child.get();
    scope.namespaces.emplace(child->name, std::move(child));
    return result;
}

std::string SymbolTable::irName(const NamespaceScope& scope, const std::string& name) {
    if (!scope.parent) {
        return name;
    }
    std::vector<std::string> components;
    for (auto current = &scope; current->parent; current = current->parent) {
        components.push_back(current->name);
    }
    std::string result = "c4r.ns.";
    for (auto it = components.rbegin(); it != components.rend(); ++it) {
        result += std::to_string(it->size()) + *it + ".";
    }
    return result + std::to_string(name.size()) + name;
}

const Symbol* SymbolTable::declare(NamespaceScope& scope, const Token& name, SymbolKind kind, const ASTNode& declaration) {
    if (scope.namespaces.contains(name.text) || scope.symbols.contains(name.text)) {
        return nullptr;
    }
    auto [it, inserted] = scope.symbols.emplace(name.text, Symbol{kind, &declaration, irName(scope, name.text), declaration.access, &scope});
    if (!inserted) {
        return nullptr;
    }
    return &it->second;
}

bool SymbolTable::allows(const NamespaceScope& owner, AccessLevel access, const NamespaceScope& requester) const {
    for (auto scope = &requester; scope; scope = scope->parent) {
        auto rule = owner.accessRules.find(scope->name);
        if (rule != owner.accessRules.end()) {
            const Symbol* target = lookup(owner, {}, Token{Identifier, scope->name, 0, 0});
            if (target && target->declaration == scope->declaration) {
                if (rule->second == AccessLevel::Foe) { return false; }
                if (rule->second == AccessLevel::Friend) { return true; }
            }
        }
        if (scope == &owner) {
            return true;
        }
    }
    return access != AccessLevel::Private;
}

bool SymbolTable::accessible(const Symbol& symbol, const NamespaceScope& requester) const {
    if (!symbol.owner) { return true; }
    if (!allows(*symbol.owner, symbol.access, requester)) { return false; }
    for (auto scope = symbol.owner; scope->parent; scope = scope->parent) {
        if (!allows(*scope->parent, scope->access, requester)) { return false; }
    }
    return true;
}

const Symbol* SymbolTable::lookup(const NamespaceScope& scope, const std::vector<Token>& qualifiers, const Token& name) const {
    const NamespaceScope* current = &scope;
    if (qualifiers.empty()) {
        for (; current; current = current->parent) {
            auto found = current->symbols.find(name.text);
            if (found != current->symbols.end()) {
                return &found->second;
            }
        }
        return nullptr;
    }
    for (; current; current = current->parent) {
        auto found = current->namespaces.find(qualifiers[0].text);
        if (found != current->namespaces.end()) {
            current = found->second.get();
            break;
        }
        if (current->symbols.contains(qualifiers[0].text)) {
            return nullptr;
        }
    }
    if (!current) {
        return nullptr;
    }
    for (std::size_t i = 1; i < qualifiers.size(); ++i) {
        auto found = current->namespaces.find(qualifiers[i].text);
        if (found == current->namespaces.end()) {
            return nullptr;
        }
        current = found->second.get();
    }
    auto found = current->symbols.find(name.text);
    if (found == current->symbols.end()) {
        return nullptr;
    }
    return &found->second;
}

} // namespace c4r
