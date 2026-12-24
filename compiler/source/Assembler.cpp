#include "Assembler.hpp"
#include "Lexer.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace c4r {

static BigInteger bitwiseAnd(const BigInteger& left, const BigInteger& right, const ScalarType& type) {
    BigInteger modulus = BigInteger::power(2, type.bits);
    BigInteger a = left;
    BigInteger b = right;
    if (a < 0) { a = a + modulus; }
    if (b < 0) { b = b + modulus; }
    BigInteger result = 0;
    BigInteger place = 1;
    for (unsigned i = 0; i < type.bits; ++i) {
        if (a % 2 != 0 && b % 2 != 0) { result = result + place; }
        a = a / 2;
        b = b / 2;
        place = place * 2;
    }
    if (type.isSigned && result >= modulus / 2) { result = result - modulus; }
    return result;
}

static std::vector<std::uint32_t> decodeUtf8Codepoints(std::string_view bytes) {
    std::vector<std::uint32_t> codepoints;
    for (std::size_t position = 0; position < bytes.size();) {
        unsigned char first = static_cast<unsigned char>(bytes[position]);
        std::size_t count = 0;
        std::uint32_t value = 0;
        if (first <= 0x7F) { count = 1; value = first; }
        else if (first >= 0xC2 && first <= 0xDF) { count = 2; value = first & 0x1F; }
        else if (first >= 0xE0 && first <= 0xEF) { count = 3; value = first & 0x0F; }
        else if (first >= 0xF0 && first <= 0xF4) { count = 4; value = first & 0x07; }
        else { throw std::runtime_error("Invalid UTF-8 string literal"); }
        if (position + count > bytes.size()) { throw std::runtime_error("Invalid UTF-8 string literal"); }
        for (std::size_t i = 1; i < count; ++i) {
            unsigned char next = static_cast<unsigned char>(bytes[position + i]);
            if ((next & 0xC0) != 0x80) { throw std::runtime_error("Invalid UTF-8 string literal"); }
            value = (value << 6) | (next & 0x3F);
        }
        if ((count == 2 && value < 0x80) || (count == 3 && value < 0x800) || (count == 4 && value < 0x10000) ||
            (value >= 0xD800 && value <= 0xDFFF) || value > 0x10FFFF) {
            throw std::runtime_error("Invalid UTF-8 string literal");
        }
        codepoints.push_back(value);
        position += count;
    }
    return codepoints;
}

static std::string encodeUtf8Codepoint(std::uint32_t value) {
    std::string result;
    if (value <= 0x7F) { result.push_back(static_cast<char>(value)); }
    else if (value <= 0x7FF) {
        result.push_back(static_cast<char>(0xC0 | (value >> 6)));
        result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
    }
    else if (value <= 0xFFFF && !(value >= 0xD800 && value <= 0xDFFF)) {
        result.push_back(static_cast<char>(0xE0 | (value >> 12)));
        result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
    }
    else if (value <= 0x10FFFF) {
        result.push_back(static_cast<char>(0xF0 | (value >> 18)));
        result.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
    }
    else { throw std::runtime_error("Invalid Unicode code point"); }
    return result;
}

std::string Assembler::assemble(const ASTNode& entry, const std::vector<const ASTNode*>& modules) {
    addressTaken_.clear();
    instances_.clear();
    mutatingMethods_.clear();
    methodCalls_.clear();
    captureRequirements_.clear();
    variableMetadata_.clear();
    callSites_.clear();
    analysisPass_ = true;
    assemblePass(entry, modules);
    propagateCaptures();
    propagateMethodMutations();
    analysisPass_ = false;
    return assemblePass(entry, modules);
}

std::string Assembler::assemblePass(const ASTNode& entry, const std::vector<const ASTNode*>& modules) {
    if (entry.type != NodeType::Program) {
        throw std::invalid_argument("Expected program node");
    }
    needsTrap_ = false;
    literalGlobals_.str("");
    literalGlobals_.clear();
    nextStringLiteral_ = 0;
    intrinsics_.clear();
    enumFunctions_.clear();
    declarationScopes_.clear();
    irNames_.clear();
    globalDeclarations_.clear();
    globalObjectInitializers_.clear();
    functionDeclarations_.clear();
    userTypes_.clear();
    typeDeclarations_.clear();
    enumValues_.clear();
    enumFunctions_.clear();
    currentObject_ = nullptr;
    symbols_.clear();
    currentNamespace_ = &symbols_.root();
    globals_.clear();
    scopes_.clear();
    localFunctions_.clear();
    pendingFunctions_.clear();
    scheduled_.clear();
    genericScopes_.clear();
    outerScopes_.clear();
    nextLocalFunction_ = 0;
    const ASTNode* mainFunction = nullptr;
    for (const auto& node : entry.children) {
        if (node->type == NodeType::FunctionDefinition && !node->externalC && node->token.text == "main") {
            mainFunction = node.get();
        }
    }
    for (const ASTNode* module : modules) {
        if (module == nullptr || module->type != NodeType::Program) {
            throw std::invalid_argument("Expected program node");
        }
        const bool entryModule = module == &entry;
        if (!entryModule) {
            for (const auto& node : module->children) {
                if (node->type == NodeType::FunctionDefinition && !node->externalC && node->token.text == "main") {
                    throw error(node->token, "Imported file cannot define main");
                }
            }
        }
        const bool registerRootVariables = mainFunction != nullptr || !entryModule;
        registerDeclarations(*module, symbols_.root(), registerRootVariables);
    }
    for (const ASTNode* module : modules) {
        resolveTypes(*module, symbols_.root(), {});
        validateTypes(*module, {});
    }
    prepareEnums();
    prepareMethods();
    std::string ir = "target datalayout = \"e-p:" + std::to_string(TypeHandler::pointerBits) + ":" +
        std::to_string(TypeHandler::pointerBits) + "\"\n";
    std::unordered_set<std::string> declaredExterns;
    ir += runtimeDeclarations(declaredExterns);
    for (const ASTNode* function : functionDeclarations_) {
        if (!function->externalC) { continue; }
        const std::string& name = irNames_.at(function);
        if (!declaredExterns.insert(name).second) {
            continue;
        }
        std::string declaration = "declare " + llvmType(*function->declaredType) + " @" + name + "(";
        for (std::size_t index = 0; index < function->children.size(); ++index) {
            if (index != 0) { declaration += ", "; }
            declaration += llvmType(*function->children[index]->declaredType);
        }
        ir += declaration + ")\n";
    }
    for (const ASTNode* type : typeDeclarations_) {
        if (type->type != NodeType::EnumDefinition) {
            ir += "%c4r.type." + irNames_.at(type) + " = type { ";
            const auto& fields = userTypes_.at(type).fields;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                if (i) { ir += ", "; }
                ir += llvmType(*fields[i]->declaredType);
            }
            ir += " }\n";
        }
    }
    for (const ASTNode* node : globalDeclarations_) {
        currentNamespace_ = declarationScopes_.at(node);
        ir += emitGlobal(*node);
    }
    for (const ASTNode* type : typeDeclarations_) {
        const auto& info = userTypes_.at(type);
        if (type->type == NodeType::EnumDefinition) { continue; }
        for (const auto& method : info.methods) {
            if (method.second->typeParameters.empty()) {
                ir += emitFunction(*method.second, false, methodSymbols_.at(method.second));
            }
        }
        for (const auto* constructor : info.constructors) { ir += emitFunction(*constructor, false, methodSymbols_.at(constructor)); }
        if (info.destructor) { ir += emitFunction(*info.destructor, false, methodSymbols_.at(info.destructor)); }
    }
    if (mainFunction) {
        if (!mainFunction->typeParameters.empty() || valueType(*mainFunction->declaredType) != ValueType::Int || mainFunction->children.size() != 1) {
            throw error(mainFunction->token, "Invalid main signature");
        }
        for (const auto& node : entry.children) {
            if (node->type != NodeType::VariableDeclaration && node->type != NodeType::FunctionDefinition &&
                node->type != NodeType::NamespaceDefinition && node->type != NodeType::ClassDefinition &&
                node->type != NodeType::StructDefinition && node->type != NodeType::EnumDefinition &&
                node->type != NodeType::ImportDeclaration) {
                throw error(node->token, "Top-level statements are not allowed with explicit main");
            }
        }
    }
    for (const ASTNode* node : functionDeclarations_) {
        if (!node->externalC && node->typeParameters.empty()) {
            ir += emitFunction(*node, node == mainFunction);
        }
    }
    if (!mainFunction) {
        ir += emitFunction(entry, true);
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
    ir += literalGlobals_.str();
    return ir;
}

std::string Assembler::runtimeDeclarations(std::unordered_set<std::string>& declared) const {
    struct RuntimeDeclaration {
        const char* name;
        const char* ir;
    };
    const RuntimeDeclaration declarations[] = {
        {"c4r_list_create", "declare ptr @c4r_list_create(i64, ptr, ptr)"},
        {"c4r_list_retain", "declare void @c4r_list_retain(ptr)"},
        {"c4r_list_release", "declare void @c4r_list_release(ptr)"},
        {"c4r_list_copy_handle", "declare void @c4r_list_copy_handle(ptr, ptr)"},
        {"c4r_list_drop_handle", "declare void @c4r_list_drop_handle(ptr)"},
        {"c4r_list_append_list", "declare void @c4r_list_append_list(ptr, ptr)"},
        {"c4r_list_append_i64", "declare void @c4r_list_append_i64(ptr, i64)"},
        {"c4r_list_append_u64", "declare void @c4r_list_append_u64(ptr, i64)"},
        {"c4r_list_append_f64", "declare void @c4r_list_append_f64(ptr, double)"},
        {"c4r_list_append_bool", "declare void @c4r_list_append_bool(ptr, i32)"},
        {"c4r_list_append_codepoint", "declare void @c4r_list_append_codepoint(ptr, i32)"},
        {"c4r_list_equal_bytes", "declare i1 @c4r_list_equal_bytes(ptr, ptr)"},
        {"c4r_list_size", "declare i64 @c4r_list_size(ptr)"},
        {"c4r_list_capacity", "declare i64 @c4r_list_capacity(ptr)"},
        {"c4r_list_push", "declare void @c4r_list_push(ptr, ptr)"},
        {"c4r_list_pop", "declare i1 @c4r_list_pop(ptr, ptr)"},
        {"c4r_list_remove", "declare i1 @c4r_list_remove(ptr, i64)"},
        {"c4r_list_at", "declare ptr @c4r_list_at(ptr, i64)"},
        {"c4r_print_i64", "declare void @c4r_print_i64(i64)"},
        {"c4r_print_u64", "declare void @c4r_print_u64(i64)"},
        {"c4r_print_f64", "declare void @c4r_print_f64(double)"},
        {"c4r_print_bool", "declare void @c4r_print_bool(i32)"},
        {"c4r_print_codepoint", "declare void @c4r_print_codepoint(i32)"},
        {"c4r_print_unichar", "declare void @c4r_print_unichar(ptr)"},
        {"c4r_print_bytes", "declare void @c4r_print_bytes(ptr, i64)"},
        {"c4r_print_codepoint_list", "declare void @c4r_print_codepoint_list(ptr)"},
        {"c4r_input_i64", "declare i64 @c4r_input_i64(i64, i64)"},
        {"c4r_input_u64", "declare i64 @c4r_input_u64(i64)"},
        {"c4r_input_f64", "declare double @c4r_input_f64()"},
        {"c4r_input_string", "declare ptr @c4r_input_string()"}
    };
    std::string ir;
    for (const RuntimeDeclaration& declaration : declarations) {
        ir += declaration.ir;
        ir += "\n";
        declared.insert(declaration.name);
    }
    return ir;
}

void Assembler::registerDeclarations(const ASTNode& node, NamespaceScope& scope, bool registerRootVariables) {
    for (const auto& child : node.children) {
        if (child->type == NodeType::AccessRule) {
            scope.accessRules.insert_or_assign(child->token.text, child->access);
            continue;
        }
        if (child->type == NodeType::NamespaceDefinition) {
            NamespaceScope* nested = symbols_.declareNamespace(scope, child->token, child->access);
            if (!nested) {
                throw error(child->token, "Duplicate namespace or symbol");
            }
            registerDeclarations(*child, *nested, registerRootVariables);
            continue;
        }
        if (child->type == NodeType::ClassDefinition || child->type == NodeType::StructDefinition || child->type == NodeType::EnumDefinition) {
            registerType(*child, scope);
            continue;
        }
        bool function = child->type == NodeType::FunctionDefinition;
        bool variable = child->type == NodeType::VariableDeclaration;
        if (!function && !variable) {
            if (node.type == NodeType::NamespaceDefinition) {
                throw error(child->token, "Only declarations are allowed in a namespace");
            }
            continue;
        }
        if (variable && !scope.parent && !registerRootVariables) {
            continue;
        }
        const Symbol* symbol = symbols_.declare(scope, child->token, function ? SymbolKind::Function : SymbolKind::Variable, *child);
        if (!symbol) {
            throw error(child->token, "Duplicate declaration '" + child->token.text + "'");
        }
        declarationScopes_[child.get()] = &scope;
        irNames_[child.get()] = symbol->irName;
        if (function) {
            if (child->externalC) {
                const_cast<Symbol*>(symbol)->irName = child->token.text;
                irNames_[child.get()] = child->token.text;
            }
            functionDeclarations_.push_back(child.get());
            std::size_t parameterCount = child->children.size();
            if (!child->externalC && parameterCount != 0) { --parameterCount; }
            for (std::size_t i = 0; i < parameterCount; ++i) {
                if (child->children[i]->declaredType->isVoid) {
                    throw error(child->children[i]->token, "Invalid parameter type");
                }
            }
        }
        else {
            globalDeclarations_.push_back(child.get());
        }
    }
}

void Assembler::registerType(const ASTNode& node, NamespaceScope& scope) {
    NamespaceScope* members = symbols_.declareType(scope, node);
    if (!members) {
        throw error(node.token, "Duplicate type '" + node.token.text + "'");
    }
    const Symbol* symbol = symbols_.lookup(scope, {}, node.token);
    auto type = std::make_shared<TypeInfo>();
    type->declaration = &node;
    type->userName = symbol->irName;
    type->userEnum = node.type == NodeType::EnumDefinition;
    userTypes_.emplace(&node, UserType{type, members});
    typeDeclarations_.push_back(&node);
    declarationScopes_[&node] = members;
    irNames_[&node] = symbol->irName;
    auto& info = userTypes_.at(&node);
    for (const auto& child : node.children) {
        if (child->type == NodeType::AccessRule) {
            members->accessRules.insert_or_assign(child->token.text, child->access);
        }
        else if (child->type == NodeType::EnumMember) {
            if (!symbols_.declare(*members, child->token, SymbolKind::EnumMember, *child)) {
                throw error(child->token, "Duplicate enum member");
            }
        }
        else if (child->type == NodeType::VariableDeclaration) {
            if (!symbols_.declare(*members, child->token, SymbolKind::Variable, *child)) {
                throw error(child->token, "Duplicate field");
            }
            info.fields.push_back(child.get());
        }
        else if (child->type == NodeType::FunctionDefinition) {
            if (!symbols_.declare(*members, child->token, SymbolKind::Function, *child)) {
                throw error(child->token, "Duplicate method");
            }
            info.methods.emplace(child->token.text, child.get());
            declarationScopes_[child.get()] = members;
        }
        else if (child->type == NodeType::ConstructorDefinition) {
            info.constructors.push_back(child.get());
            declarationScopes_[child.get()] = members;
        }
        else if (child->type == NodeType::DestructorDefinition) {
            if (info.destructor) { throw error(child->token, "Duplicate destructor"); }
            info.destructor = child.get();
            declarationScopes_[child.get()] = members;
        }
        else if (child->type == NodeType::ClassDefinition || child->type == NodeType::StructDefinition || child->type == NodeType::EnumDefinition) {
            registerType(*child, *members);
        }
        else {
            throw error(child->token, "Invalid type member");
        }
    }
}

void Assembler::resolveType(Type type, NamespaceScope& scope, const std::unordered_set<std::string>& parameters, const Token& token) {
    if (!type) { return; }
    if (type->pointee) { resolveType(type->pointee, scope, parameters, token); return; }
    if (type->element) {
        resolveType(type->element, scope, parameters, token);
        return;
    }
    if (type->declaration || type->parameterName.empty()) { return; }
    if (type->qualifiers.empty() && parameters.contains(type->parameterName)) { return; }
    Token name{Identifier, type->parameterName, token.line, token.column};
    const Symbol* symbol = symbols_.lookup(scope, type->qualifiers, name);
    if (!symbol || symbol->kind != SymbolKind::Type) {
        throw error(token, "Undefined type '" + name.text + "'");
    }
    if (!symbols_.accessible(*symbol, scope)) { throw error(token, "Type is inaccessible"); }
    const auto& resolved = userTypes_.at(symbol->declaration).type;
    type->declaration = resolved->declaration;
    type->userName = resolved->userName;
    type->userEnum = resolved->userEnum;
    type->parameterName.clear();
    type->qualifiers.clear();
}

void Assembler::resolveTypes(const ASTNode& node, NamespaceScope& scope, std::unordered_set<std::string> parameters) {
    NamespaceScope* current = &scope;
    auto found = declarationScopes_.find(&node);
    if (found != declarationScopes_.end()) { current = found->second; }
    if (node.type == NodeType::NamespaceDefinition) {
        current = scope.namespaces.at(node.token.text).get();
    }
    for (const auto& parameter : node.typeParameters) { parameters.insert(parameter.text); }
    resolveType(node.declaredType, *current, parameters, node.token);
    if (node.noStd && node.declaredType && node.declaredType->isList) {
        std::string feature = "List";
        const TypeInfo& type = *node.declaredType;
        const bool stringType = type.element && type.element->isList && type.element->element &&
            !type.element->element->element && type.element->element->scalar == ValueType::Int8;
        if (stringType) {
            feature = "string";
        }
        throw error(node.token, "'" + feature + "' is not available under #pragma NO_STD");
    }
    for (const auto& type : node.typeArguments) { resolveType(type, *current, parameters, node.token); }
    if (node.receiver) { resolveTypes(*node.receiver, *current, parameters); }
    for (const auto& child : node.children) { resolveTypes(*child, *current, parameters); }
}

void Assembler::prepareEnums() {
    for (const ASTNode* node : typeDeclarations_) {
        if (node->type != NodeType::EnumDefinition) { continue; }
        auto& info = userTypes_.at(node);
        currentNamespace_ = info.scope;
        if (!node->functionEnum && !TypeHandler::integer(valueType(*node->declaredType))) {
            throw error(node->token, "Enum base must be an integer type");
        }
        BigInteger next = 0;
        const ASTNode* functionSignature = nullptr;
        for (const auto& member : node->children) {
            if (member->type == NodeType::AccessRule) { continue; }
            if (node->functionEnum) {
                if (member->children.empty() || member->children[0]->type != NodeType::FunctionExpression) {
                    throw error(member->token, "Function enum member requires a function");
                }
                const ASTNode& function = *member->children[0];
                if (!TypeHandler::equal(*function.declaredType, *node->declaredType) ||
                    (functionSignature && !sameSignature(*functionSignature, function))) {
                    throw error(member->token, "Function enum signature mismatch");
                }
                functionSignature = &function;
                const Symbol* symbol = symbols_.lookup(*info.scope, {}, member->token);
                enumFunction(*symbol, member->token);
                continue;
            }
            if (!member->children.empty()) {
                bool previous = foldingConstants_;
                foldingConstants_ = true;
                Value value = emitExpression(*member->children[0], valueType(*node->declaredType));
                foldingConstants_ = previous;
                if (value.type != valueType(*node->declaredType) || !value.constant) {
                    throw error(member->token, "Enum value must be an integer constant");
                }
                next = *value.constant;
            }
            if (!TypeHandler::fits(valueType(*node->declaredType), next)) {
                throw error(member->token, "Enum value out of range");
            }
            enumValues_.emplace(member.get(), next);
            next = next + 1;
        }
    }
    currentNamespace_ = &symbols_.root();
}

void Assembler::validateObjectLayout(const TypeInfo& type, std::unordered_set<const ASTNode*>& visiting) const {
    if (type.element) {
        validateObjectLayout(*type.element, visiting);
        return;
    }
    if (!type.declaration || type.userEnum) { return; }
    if (!visiting.insert(type.declaration).second) {
        throw error(type.declaration->token, "Recursive object layout requires indirection");
    }
    for (const auto* field : userTypes_.at(type.declaration).fields) {
        validateObjectLayout(*field->declaredType, visiting);
    }
    visiting.erase(type.declaration);
}

void Assembler::prepareMethods() {
    methodOwners_.clear();
    methodSymbols_.clear();
    for (const ASTNode* type : typeDeclarations_) {
        if (type->type == NodeType::EnumDefinition) { continue; }
        std::unordered_set<const ASTNode*> visiting;
        validateObjectLayout(*userTypes_.at(type).type, visiting);
        const auto& info = userTypes_.at(type);
        std::string prefix = irNames_.at(type);
        for (const auto& method : info.methods) {
            methodOwners_[method.second] = type;
            methodSymbols_[method.second] = "c4r.method." + prefix + "." + method.first;
        }
        for (std::size_t i = 0; i < info.constructors.size(); ++i) {
            const ASTNode* constructor = info.constructors[i];
            for (std::size_t j = 0; j < i; ++j) {
                if (sameSignature(*constructor, *info.constructors[j])) {
                    throw error(constructor->token, "Duplicate constructor signature");
                }
            }
            methodOwners_[constructor] = type;
            methodSymbols_[constructor] = "c4r.ctor." + prefix + "." + std::to_string(i);
        }
        if (info.destructor) {
            methodOwners_[info.destructor] = type;
            methodSymbols_[info.destructor] = "c4r.dtor." + prefix;
        }
    }
}

bool Assembler::needsDestruction(const TypeInfo& type) const {
    if (type.isList) { return true; }
    if (type.element) { return needsDestruction(*type.element); }
    if (!type.declaration || type.userEnum) { return false; }
    const auto& info = userTypes_.at(type.declaration);
    if (info.destructor) { return true; }
    for (const auto* field : info.fields) {
        if (needsDestruction(*field->declaredType)) { return true; }
    }
    return false;
}

bool Assembler::containsObject(const TypeInfo& type) const {
    if (type.element) { return containsObject(*type.element); }
    return type.declaration && !type.userEnum;
}

void Assembler::destroy(const TypeInfo& type, const std::string& address) {
    if (!needsDestruction(type)) { return; }
    if (type.isList) {
        std::string list = registerName();
        output_ << "    " << list << " = load ptr, ptr " << address << "\n";
        output_ << "    call void @c4r_list_release(ptr " << list << ")\n";
        return;
    }
    if (type.element) {
        for (std::size_t i = type.length; i > 0; --i) {
            std::string element = registerName();
            output_ << "    " << element << " = getelementptr " << llvmType(type) << ", ptr " << address
                    << ", i32 0, i64 " << i - 1 << "\n";
            destroy(*type.element, element);
        }
        return;
    }
    const auto& info = userTypes_.at(type.declaration);
    if (info.destructor) {
        if (!analysisPass_) {
            Symbol destructor{SymbolKind::Function, info.destructor, methodSymbols_.at(info.destructor), info.destructor->access, info.scope};
            if (!symbols_.accessible(destructor, *currentNamespace_)) {
                throw error(info.destructor->token, "Destructor is inaccessible");
            }
        }
        output_ << "    call void @" << methodSymbols_.at(info.destructor) << "(ptr " << address << ")\n";
    }
    NamespaceScope* previousScope = currentNamespace_;
    currentNamespace_ = info.scope;
    for (auto it = info.fields.rbegin(); it != info.fields.rend(); ++it) {
        const ASTNode* field = *it;
        if (!needsDestruction(*field->declaredType)) { continue; }
        auto index = std::find(info.fields.begin(), info.fields.end(), field) - info.fields.begin();
        std::string member = registerName();
        output_ << "    " << member << " = getelementptr " << llvmType(type) << ", ptr " << address << ", i32 0, i32 " << index << "\n";
        destroy(*field->declaredType, member);
    }
    currentNamespace_ = previousScope;
}

void Assembler::destroyScope(std::size_t depth) {
    for (std::size_t i = owners_.size(); i > depth; --i) {
        for (auto it = owners_[i - 1].rbegin(); it != owners_[i - 1].rend(); ++it) {
            destroy(*it->value.arrayType, it->value.operand);
        }
    }
}

void Assembler::destroyTemporaries(std::size_t depth) {
    while (temporaries_.size() > depth) {
        Value value = temporaries_.back();
        temporaries_.pop_back();
        destroy(*value.arrayType, value.operand);
    }
}

void Assembler::consumeTemporary(const Value& value) {
    if (!value.temporary) { return; }
    auto found = std::find_if(temporaries_.begin(), temporaries_.end(), [&value](const Value& item) {
        return item.operand == value.operand;
    });
    if (found != temporaries_.end()) { temporaries_.erase(found); }
}

void Assembler::propagateMethodMutations() {
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& call : methodCalls_) {
            if (mutatingMethods_.contains(call.second) && mutatingMethods_.insert(call.first).second) { changed = true; }
        }
    }
}

Assembler::ElementAddress Assembler::fieldAddress(const Value& object, const Token& name) {
    if (object.type != ValueType::Object || !object.arrayType || !object.arrayType->declaration) {
        throw error(name, "Member access requires an object");
    }
    const auto& info = userTypes_.at(object.arrayType->declaration);
    const Symbol* symbol = symbols_.lookup(*info.scope, {}, name);
    if (!symbol || symbol->owner != info.scope || symbol->kind != SymbolKind::Variable) {
        throw error(name, "Unknown field '" + name.text + "'");
    }
    if (!symbols_.accessible(*symbol, *currentNamespace_)) { throw error(name, "Field is inaccessible"); }
    const ASTNode* field = symbol->declaration;
    auto index = std::find(info.fields.begin(), info.fields.end(), field) - info.fields.begin();
    std::string address = registerName();
    output_ << "    " << address << " = getelementptr " << llvmType(*object.arrayType)
            << ", ptr " << object.operand << ", i32 0, i32 " << index << "\n";
    if (object.operand == selfAddress_ || selfDerived_.contains(object.operand)) { selfDerived_.insert(address); }
    bool writable = object.writable && field->mutableVariable;
    if (currentFunction_ && currentFunction_->type == NodeType::ConstructorDefinition &&
        object.operand == selfAddress_ && !initializedFields_.contains(field)) {
        writable = true;
    }
    return {field->declaredType, address, writable, field, object.origin, nullptr, object.lifetime};
}

Assembler::Value Assembler::readField(const ElementAddress& field) {
    if (currentFunction_ && currentFunction_->type == NodeType::ConstructorDefinition &&
        selfDerived_.contains(field.address) && !initializedFields_.contains(field.field) && !initializingFields_) {
        throw error(field.field->token, "Field is not initialized");
    }
    Value value{valueType(*field.type), field.address};
    if (field.type->element || field.type->declaration || field.type->pointee) { value.arrayType = field.type; }
    if (value.type == ValueType::Object || value.type == ValueType::Array) { value.origin = field.origin; }
    value.lifetime = field.lifetime;
    value.writable = field.writable;
    if (value.type == ValueType::Object || value.type == ValueType::Array) { return value; }
    std::string result = registerName();
    output_ << "    " << result << " = load " << llvmType(*field.type) << ", ptr " << field.address << "\n";
    value.operand = result;
    return value;
}

void Assembler::defaultInitialize(const Type& type, const Token& token, const std::string& address) {
    if (type->element) {
        for (std::size_t i = 0; i < type->length; ++i) {
            std::string element = registerName();
            output_ << "    " << element << " = getelementptr " << llvmType(*type) << ", ptr " << address
                    << ", i32 0, i64 " << i << "\n";
            defaultInitialize(type->element, token, element);
        }
    }
    else if (type->declaration && !type->userEnum) {
        std::string previous = constructionTarget_;
        constructionTarget_ = address;
        std::vector<std::unique_ptr<ASTNode>> empty;
        construct(type, token, empty, userTypes_.at(type->declaration).constructors.empty());
        constructionTarget_ = previous;
    }
    else {
        output_ << "    store " << llvmType(*type) << " zeroinitializer, ptr " << address << "\n";
    }
}

void Assembler::initializeFields(const Type& type, const std::string& address, const std::vector<std::unique_ptr<ASTNode>>* initializers, bool partial) {
    const auto& info = userTypes_.at(type->declaration);
    if (initializers && initializers->size() > info.fields.size()) {
        throw error(type->declaration->token, "Too many field initializers");
    }
    auto oldNamespace = currentNamespace_;
    auto oldObject = currentObject_;
    auto oldSelf = selfAddress_;
    bool oldInitializing = initializingFields_;
    initializingFields_ = true;
    currentNamespace_ = info.scope;
    currentObject_ = type->declaration;
    selfAddress_ = address;
    Value self{ValueType::Object, address};
    self.arrayType = type;
    self.writable = true;
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
        const ASTNode* field = info.fields[i];
        ElementAddress destination = fieldAddress(self, field->token);
        std::optional<Value> value;
        if (initializers && i < initializers->size()) {
            Symbol symbol{SymbolKind::Variable, field, "", field->access, info.scope};
            if (!symbols_.accessible(symbol, *oldNamespace)) { throw error(field->token, "Field is inaccessible"); }
            currentNamespace_ = oldNamespace;
            currentObject_ = oldObject;
            selfAddress_ = oldSelf;
            initializingFields_ = oldInitializing;
            std::string target = constructionTarget_;
            constructionTarget_ = destination.address;
            const ASTNode& expression = *(*initializers)[i];
            if (field->declaredType->element) {
                initializeArray(expression, *field->declaredType, destination.address);
                value = Value{ValueType::Array, destination.address};
                value->arrayType = field->declaredType;
            }
            else if (expression.type == NodeType::ArrayInitializer && field->declaredType->declaration && !field->declaredType->userEnum) {
                value = construct(field->declaredType, field->token, expression.children, true);
            }
            else { value = emitExpression(expression, valueType(*field->declaredType)); }
            constructionTarget_ = target;
            currentNamespace_ = info.scope;
            currentObject_ = type->declaration;
            selfAddress_ = address;
            initializingFields_ = true;
        }
        else if (!field->children.empty()) {
            std::string target = constructionTarget_;
            constructionTarget_ = destination.address;
            if (field->declaredType->element) {
                initializeArray(*field->children[0], *field->declaredType, destination.address);
                value = Value{ValueType::Array, destination.address, std::nullopt, field->declaredType};
            }
            else { value = emitExpression(*field->children[0], valueType(*field->declaredType)); }
            constructionTarget_ = target;
        }
        else if (field->declaredType->element && containsObject(*field->declaredType)) {
            defaultInitialize(field->declaredType, field->token, destination.address);
            value = Value{ValueType::Array, destination.address, std::nullopt, field->declaredType};
        }
        else if (field->declaredType->declaration && !field->declaredType->userEnum) {
            const auto& nested = userTypes_.at(field->declaredType->declaration);
            if (!nested.constructors.empty() || !partial) {
                std::string target = constructionTarget_;
                constructionTarget_ = destination.address;
                std::vector<std::unique_ptr<ASTNode>> empty;
                value = construct(nested.type, field->token, empty, nested.constructors.empty());
                constructionTarget_ = target;
            }
        }
        if (!value) {
            if (!partial) {
                output_ << "    store " << llvmType(*field->declaredType) << " zeroinitializer, ptr " << destination.address << "\n";
                initializedFields_.insert(field);
            }
            continue;
        }
        if (!matches(*value, *field->declaredType)) { throw error(field->token, "Field initializer type mismatch"); }
        if (value->type == ValueType::Object && value->operand != destination.address && !value->temporary) {
            value = copyObject(field->declaredType, *value, field->token, destination.address);
        }
        if (value->type == ValueType::Object || value->type == ValueType::Array) {
            if (value->operand != destination.address) {
                throw error(field->token, "Object copy is not permitted");
            }
            consumeTemporary(*value);
        }
        else {
            output_ << "    store " << llvmType(*field->declaredType) << " " << value->operand << ", ptr " << destination.address << "\n";
        }
        initializedFields_.insert(field);
    }
    currentNamespace_ = oldNamespace;
    currentObject_ = oldObject;
    selfAddress_ = oldSelf;
    initializingFields_ = oldInitializing;
}

Assembler::Value Assembler::copyObject(const Type& type, const Value& source, const Token& token, const std::string& destination) {
    if (!matches(source, *type) || needsDestruction(*type)) {
        throw error(token, "Object copy is not permitted");
    }
    const auto& info = userTypes_.at(type->declaration);
    const ASTNode* selected = nullptr;
    for (const auto* constructor : info.constructors) {
        if (constructor->children.size() == 2 && TypeHandler::equal(*constructor->children[0]->declaredType, *type)) {
            selected = constructor;
            break;
        }
    }
    if (!selected) { throw error(token, "Object copy requires an explicit copy constructor"); }
    Symbol symbol{SymbolKind::Function, selected, methodSymbols_.at(selected), selected->access, info.scope};
    if (!symbols_.accessible(symbol, *currentNamespace_)) { throw error(token, "Copy constructor is inaccessible"); }
    output_ << "    call void @" << methodSymbols_.at(selected) << "(ptr " << destination << ", ptr " << source.operand << ")\n";
    Value result{ValueType::Object, destination};
    result.arrayType = type;
    return result;
}

void Assembler::copyArray(const Type& type, const std::string& source, const std::string& destination, const Token& token) {
    if (needsDestruction(*type)) { throw error(token, "Copying a destructible array is not permitted"); }
    if (!containsObject(*type)) {
        std::string value = registerName();
        output_ << "    " << value << " = load " << llvmType(*type) << ", ptr " << source << "\n";
        output_ << "    store " << llvmType(*type) << " " << value << ", ptr " << destination << "\n";
        return;
    }
    for (std::size_t i = 0; i < type->length; ++i) {
        std::string from = registerName();
        std::string to = registerName();
        output_ << "    " << from << " = getelementptr " << llvmType(*type) << ", ptr " << source << ", i32 0, i64 " << i << "\n";
        output_ << "    " << to << " = getelementptr " << llvmType(*type) << ", ptr " << destination << ", i32 0, i64 " << i << "\n";
        if (type->element->element) { copyArray(type->element, from, to, token); }
        else {
            Value value{ValueType::Object, from};
            value.arrayType = type->element;
            copyObject(type->element, value, token, to);
        }
    }
}

Assembler::Value Assembler::construct(const Type& type, const Token& token,
    const std::vector<std::unique_ptr<ASTNode>>& arguments, bool aggregate) {
    if (!type->declaration || type->userEnum) { throw error(token, "Type cannot be constructed"); }
    const auto& info = userTypes_.at(type->declaration);
    std::string target = constructionTarget_;
    std::string previousTarget = target;
    bool temporary = target.empty();
    constructionTarget_.clear();
    std::vector<const ASTNode*> candidates;
    for (const auto* constructor : info.constructors) {
        if (constructor->children.size() == arguments.size() + 1) { candidates.push_back(constructor); }
    }
    if (info.constructors.empty() && !aggregate) { throw error(token, "No constructor is declared"); }
    if (info.constructors.empty()) {
        if (target.empty()) {
            target = registerName();
            allocations_ << "    " << target << " = alloca " << llvmType(*type) << "\n";
        }
        if (target == replacementTarget_ && !target.empty() && needsDestruction(*type)) {
            throw error(token, "Replacing a destructible aggregate requires a constructor");
        }
        initializeFields(type, target, &arguments);
        Value result{ValueType::Object, target};
        result.arrayType = type;
        result.temporary = temporary;
        if (temporary) { result.origin = Origin::Local; }
        if (temporary && needsDestruction(*type)) { temporaries_.push_back(result); }
        constructionTarget_ = previousTarget;
        return result;
    }
    std::vector<Value> values;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        std::optional<ValueType> expected;
        if (candidates.size() == 1) { expected = valueType(*candidates[0]->children[i]->declaredType); }
        else if (info.constructors.empty() && i < info.fields.size()) { expected = valueType(*info.fields[i]->declaredType); }
        values.push_back(emitExpression(*arguments[i], expected));
    }
    const ASTNode* selected = nullptr;
    for (const auto* candidate : candidates) {
        bool match = true;
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (!matches(values[i], *candidate->children[i]->declaredType)) { match = false; }
        }
        if (match) {
            if (selected) { throw error(token, "Ambiguous constructor"); }
            selected = candidate;
        }
    }
    if (!info.constructors.empty() && !selected) { throw error(token, "No matching constructor"); }
    if (selected) {
        if (needsDestruction(*type) && selected->children.size() == 2 &&
            TypeHandler::equal(*selected->children[0]->declaredType, *type)) {
            throw error(token, "Destructible objects cannot be copied");
        }
        Symbol constructor{SymbolKind::Function, selected, methodSymbols_.at(selected), selected->access, info.scope};
        if (!symbols_.accessible(constructor, *currentNamespace_)) { throw error(token, "Constructor is inaccessible"); }
    }
    if (target.empty()) {
        target = registerName();
        allocations_ << "    " << target << " = alloca " << llvmType(*type) << "\n";
    }
    if (selected) {
        if (target == replacementTarget_ && !target.empty()) { destroy(*type, target); }
        std::string parameters = "ptr " + target;
        for (std::size_t i = 0; i < values.size(); ++i) {
            const auto& formal = *selected->children[i]->declaredType;
            if (values[i].type == ValueType::Object) {
                if (!values[i].temporary && !TypeHandler::equal(formal, *type)) {
                    std::string storage = registerName();
                    allocations_ << "    " << storage << " = alloca " << llvmType(formal) << "\n";
                    values[i] = copyObject(selected->children[i]->declaredType, values[i], token, storage);
                }
                else if (needsDestruction(formal) && !values[i].temporary) { throw error(token, "Object copy is not permitted"); }
                parameters += ", ptr " + values[i].operand;
                consumeTemporary(values[i]);
            }
            else if (formal.element) {
                if (needsDestruction(formal)) {
                    if (formal.isList) {
                        std::string handle = registerName();
                        std::string storage = registerName();
                        output_ << "    " << handle << " = load ptr, ptr " << values[i].operand << "\n";
                        output_ << "    call void @c4r_list_retain(ptr " << handle << ")\n";
                        allocations_ << "    " << storage << " = alloca ptr\n";
                        output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
                        parameters += ", ptr " + storage;
                        continue;
                    }
                    if (!values[i].temporary) { throw error(token, "Copying a destructible array is not permitted"); }
                    parameters += ", ptr " + values[i].operand;
                    consumeTemporary(values[i]);
                }
                else {
                    std::string storage = values[i].operand;
                    if (containsObject(formal) && !values[i].temporary) {
                        storage = registerName();
                        allocations_ << "    " << storage << " = alloca " << llvmType(formal) << "\n";
                        copyArray(selected->children[i]->declaredType, values[i].operand, storage, token);
                    }
                    Value array{ValueType::Array, storage, std::nullopt, selected->children[i]->declaredType};
                    parameters += ", " + llvmType(formal) + " " + loadAggregate(array);
                }
            }
            else { parameters += ", " + llvmType(formal) + " " + values[i].operand; }
        }
        invalidatePointerFacts();
        output_ << "    call void @" << methodSymbols_.at(selected) << "(" << parameters << ")\n";
    }
    Value result{ValueType::Object, target};
    result.arrayType = type;
    result.temporary = temporary;
    if (temporary) { result.origin = Origin::Local; }
    if (temporary && needsDestruction(*type)) {
        temporaries_.push_back(result);
    }
    constructionTarget_ = previousTarget;
    return result;
}

void Assembler::validateType(Type type, const std::unordered_set<std::string>& names, const Token& token) {
    if (type && type->element) { validateType(type->element, names, token); return; }
    if (type && type->pointee) { validateType(type->pointee, names, token); return; }
    if (type && !type->parameterName.empty() && !names.contains(type->parameterName)) {
        throw error(token, "Undefined type parameter '" + type->parameterName + "'");
    }
}

void Assembler::validateTypes(const ASTNode& node, std::unordered_set<std::string> names) {
    for (const auto& parameter : node.typeParameters) {
        names.insert(parameter.text);
    }
    validateType(node.declaredType, names, node.token);
    for (const auto& type : node.typeArguments) {
        validateType(type, names, node.token);
    }
    if (node.receiver) { validateTypes(*node.receiver, names); }
    for (const auto& child : node.children) {
        validateTypes(*child, names);
    }
}

Assembler::Type Assembler::substitute(const Type& type, const Substitutions& bindings) {
    if (!type) {
        return {};
    }
    if (type->pointee) {
        auto result = std::make_shared<TypeInfo>();
        result->pointee = substitute(type->pointee, bindings);
        result->pointeeMutable = type->pointeeMutable;
        return result;
    }
    if (type->element) {
        auto result = std::make_shared<TypeInfo>(substitute(type->element, bindings), type->length);
        result->isList = type->isList;
        return result;
    }
    auto found = bindings.find(type->parameterName);
    if (found != bindings.end()) {
        return found->second;
    }
    return type;
}

std::unique_ptr<ASTNode> Assembler::specialize(const ASTNode& node, const Substitutions& bindings) {
    auto copy = std::make_unique<ASTNode>();
    copy->type = node.type;
    copy->token = node.token;
    copy->operators = node.operators;
    copy->mutableVariable = node.mutableVariable;
    copy->constantVariable = node.constantVariable;
    copy->qualifiers = node.qualifiers;
    copy->noStd = node.noStd;
    if (node.receiver) { copy->receiver = specialize(*node.receiver, bindings); }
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

void Assembler::inferType(const TypeInfo& formal, const Type& actual, Substitutions& bindings, const Token& token) const {
    if (!formal.parameterName.empty()) {
        auto [it, inserted] = bindings.emplace(formal.parameterName, actual);
        if (!inserted && !TypeHandler::equal(*it->second, *actual)) {
            throw error(token, "Conflicting types for '" + formal.parameterName + "'");
        }
        return;
    }
    if (formal.element && actual->element && formal.isList == actual->isList && formal.length == actual->length) {
        inferType(*formal.element, actual->element, bindings, token);
    }
    else if (formal.pointee && actual->pointee && formal.pointeeMutable == actual->pointeeMutable) {
        inferType(*formal.pointee, actual->pointee, bindings, token);
    }
    else if (!TypeHandler::equal(formal, *actual)) {
        throw error(token, "Function argument type mismatch");
    }
}

Assembler::FunctionSymbol Assembler::instantiate(const ASTNode& definition, const std::vector<Type>& types,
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
        if (argument.type != ValueType::Array && argument.type != ValueType::Object && argument.type != ValueType::Enum &&
            argument.type != ValueType::Pointer && argument.type != ValueType::Null &&
            argument.type != ValueType::Function && argument.type != ValueType::Void) {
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
    declarationScopes_[instance.body.get()] = declarationScopes_.at(&definition);
    auto owner = methodOwners_.find(&definition);
    if (owner != methodOwners_.end()) {
        methodOwners_[instance.body.get()] = owner->second;
        methodSymbols_[instance.body.get()] = instance.symbol;
        if (analysisPass_) { methodCalls_.emplace_back(&definition, instance.body.get()); }
    }
    if (scheduled_.insert(instance.body.get()).second) {
        pendingFunctions_.push_back({instance.body.get(), instance.symbol, {}, &definition});
    }
    return {instance.body.get(), instance.symbol};
}

void Assembler::propagateCaptures() {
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

bool Assembler::requiresAddress(const ASTNode* declaration) const {
    if (addressTaken_.contains(declaration)) { return true; }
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

std::string Assembler::emitFunction(const ASTNode& function, bool entryPoint, const std::string& localSymbol) {
    pointerFacts_.clear();
    nonnullMemory_.clear();
    auto method = methodOwners_.find(&function);
    currentObject_ = nullptr;
    if (method != methodOwners_.end()) { currentObject_ = method->second; }
    selfAddress_ = "%self";
    selfDerived_.clear();
    replacementTarget_.clear();
    initializedFields_.clear();
    owners_.clear();
    temporaries_.clear();
    constructionTarget_.clear();
    auto scope = declarationScopes_.find(&function);
    currentNamespace_ = &symbols_.root();
    if (scope != declarationScopes_.end()) {
        currentNamespace_ = scope->second;
    }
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
    currentFunctionIsLocal_ = !localSymbol.empty() && !currentObject_;
    standardDisabled_ = function.noStd;
    capturePointers_.clear();
    explicitCaptures_.clear();
    scopes_.emplace_back();
    owners_.emplace_back();
    localFunctions_.emplace_back();
    ValueType returnType = ValueType::Int;
    if (!entryPoint) {
        returnType = valueType(*function.declaredType);
    }
    values_.push_back({"", returnType, {}});
    if (!entryPoint && function.declaredType->declaration) { values_.back().typeInfo = function.declaredType; }
    if (!entryPoint && function.declaredType->pointee) { values_.back().typeInfo = function.declaredType; }
    std::string name = "main";
    std::string parameters;
    bool indirectResult = returnType == ValueType::Object ||
        (returnType == ValueType::Array && needsDestruction(*function.declaredType));
    if (indirectResult) { parameters = "ptr %result"; }
    if (currentObject_) {
        if (!parameters.empty()) { parameters += ", "; }
        parameters += "ptr %self";
    }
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
    if (function.type == NodeType::FunctionDefinition || function.type == NodeType::FunctionExpression ||
        function.type == NodeType::ConstructorDefinition || function.type == NodeType::DestructorDefinition) {
        name = function.token.text;
        auto irName = irNames_.find(&function);
        if (irName != irNames_.end()) {
            name = irName->second;
        }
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
            bool objectParameter = valueType(*type) == ValueType::Object;
            bool ownedArray = type->element && needsDestruction(*type);
            if (objectParameter || ownedArray) { parameters += "ptr " + argument; }
            else { parameters += irType + " " + argument; }
            Value value{valueType(*type), argument};
            if (type->declaration) { value.arrayType = type; }
            if (type->pointee) {
                value.arrayType = type;
                value.origin = Origin::Parameter;
                pointerFacts_[&parameter] = {false, Origin::Parameter};
            }
            if (objectParameter) {
                value.writable = parameter.mutableVariable;
                if (needsDestruction(*type)) { owners_.back().push_back({value, parameter.mutableVariable, true, &parameter, &function}); }
            }
            if (type->element) {
                value.arrayType = type;
                value.writable = parameter.mutableVariable;
                if (ownedArray) { owners_.back().push_back({value, parameter.mutableVariable, true, &parameter, &function}); }
            }
            bool stored = !objectParameter && !ownedArray && (type->element || parameter.mutableVariable || requiresAddress(&parameter));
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
        if (entryPoint) { initializeGlobals(); }
        if (currentFunction_->type == NodeType::ConstructorDefinition) {
            initializeFields(userTypes_.at(currentObject_).type, selfAddress_, nullptr, true);
        }
        emitStatements(*function.children.back());
        if (currentFunction_->type == NodeType::ConstructorDefinition) {
            for (const ASTNode* field : userTypes_.at(currentObject_).fields) {
                if (!initializedFields_.contains(field)) { throw error(field->token, "Field is not initialized"); }
            }
        }
    }
    else {
        if (entryPoint) { initializeGlobals(); }
        for (const auto& node : function.children) {
            if (node->type != NodeType::FunctionDefinition && node->type != NodeType::NamespaceDefinition &&
                node->type != NodeType::ClassDefinition && node->type != NodeType::StructDefinition && node->type != NodeType::EnumDefinition &&
                node->type != NodeType::ImportDeclaration &&
                (!terminated_ || node->type == NodeType::CaptureDeclaration)) {
                emitStatement(*node);
            }
        }
    }
    if (!terminated_) {
        destroyTemporaries();
        destroyScope(0);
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
        if (indirectResult) { resultType = "void"; }
        else { resultType = llvmType(*function.declaredType); }
    }
    std::string linkage;
    if (!localSymbol.empty()) {
        linkage = "internal ";
    }
    return "define " + linkage + resultType + " @" + name + "(" + parameters + ") {\nentry:\n" +
        allocations_.str() + output_.str() + "}\n";
}

void Assembler::validateGlobalConstant(const ASTNode& node) const {
    if (node.type != NodeType::BooleanLiteral && node.type != NodeType::IntegerLiteral && node.type != NodeType::FloatingLiteral &&
        node.type != NodeType::CharacterLiteral && node.type != NodeType::UnaryExpression &&
        node.type != NodeType::BinaryExpression && node.type != NodeType::ChainedComparison) {
        throw error(node.token, "Global initializer must be a constant expression");
    }
    for (const auto& child : node.children) {
        validateGlobalConstant(*child);
    }
}

Assembler::GlobalAddress Assembler::globalAddress(const ASTNode& node) const {
    if (node.type == NodeType::Identifier) {
        const Symbol* binding = symbols_.lookup(*currentNamespace_, node.qualifiers, node.token);
        if (!binding || binding->kind != SymbolKind::Variable || !declarationScopes_.contains(binding->declaration) ||
            !symbols_.accessible(*binding, *currentNamespace_) || binding->declaration->declaredType->inferred) {
            throw error(node.token, "Expected an explicitly typed accessible global variable");
        }
        return {binding->declaration->declaredType, "@" + binding->irName, binding->declaration->mutableVariable};
    }
    if (node.type == NodeType::MemberAccess) {
        GlobalAddress base = globalAddress(*node.children[0]);
        if (!base.type->declaration || base.type->userEnum) { throw error(node.token, "Expected an object"); }
        const auto& info = userTypes_.at(base.type->declaration);
        const Symbol* field = symbols_.lookup(*info.scope, {}, node.token);
        if (!field || field->owner != info.scope || field->kind != SymbolKind::Variable ||
            !symbols_.accessible(*field, *currentNamespace_)) { throw error(node.token, "Field is inaccessible"); }
        auto position = std::find(info.fields.begin(), info.fields.end(), field->declaration) - info.fields.begin();
        std::string operand = "getelementptr (" + llvmType(*base.type) + ", ptr " + base.operand +
            ", i32 0, i32 " + std::to_string(position) + ")";
        return {field->declaration->declaredType, operand, base.writable && field->declaration->mutableVariable};
    }
    if (node.type == NodeType::Index) {
        GlobalAddress base = globalAddress(*node.children[0]);
        const ASTNode& index = *node.children[1];
        if (!base.type->element || index.type != NodeType::IntegerLiteral) {
            throw error(node.token, "Global array address requires a constant index");
        }
        std::string_view text = index.token.text;
        int radix = 10;
        if (text.starts_with("0x") || text.starts_with("0X")) { radix = 16; text.remove_prefix(2); }
        std::size_t value = 0;
        auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, radix);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value >= base.type->length) {
            throw error(index.token, "Array index out of bounds");
        }
        std::string operand = "getelementptr (" + llvmType(*base.type) + ", ptr " + base.operand +
            ", i32 0, i64 " + std::to_string(value) + ")";
        return {base.type->element, operand, base.writable};
    }
    throw error(node.token, "Expected a global address");
}

std::string Assembler::globalPointerInitializer(const ASTNode& node, const TypeInfo& type) const {
    if (node.type == NodeType::NullLiteral) { return "null"; }
    if (node.type != NodeType::UnaryExpression || node.token.text != "&") {
        throw error(node.token, "Global pointer requires nullptr or a global address");
    }
    GlobalAddress address = globalAddress(*node.children[0]);
    if (!TypeHandler::equal(*type.pointee, *address.type) || (type.pointeeMutable && !address.writable)) {
        throw error(node.token, "Pointer initializer type mismatch");
    }
    return address.operand;
}

std::string Assembler::globalInitializer(const ASTNode& node, const TypeInfo& type, Value* scalar) {
    if (type.pointee) { return globalPointerInitializer(node, type); }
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

std::string Assembler::emitGlobal(const ASTNode& node) {
    standardDisabled_ = node.noStd;
    const std::string& symbol = irNames_.at(&node);
    std::string name = "@" + symbol;
    Type pointerType = node.declaredType;
    const ASTNode& first = *node.children[0];
    if (pointerType->inferred && first.type == NodeType::UnaryExpression && first.token.text == "&") {
        GlobalAddress address = globalAddress(*first.children[0]);
        pointerType = std::make_shared<TypeInfo>();
        pointerType->pointee = address.type;
        pointerType->pointeeMutable = address.writable;
    }
    if (pointerType->pointee) {
        const ASTNode& initializer = *node.children[0];
        std::string operand = globalPointerInitializer(initializer, *pointerType);
        Value value{ValueType::Pointer, name, std::nullopt, pointerType};
        globals_.emplace(symbol, Variable{value, node.mutableVariable, true, &node});
        std::string kind = "constant";
        if (node.mutableVariable) { kind = "global"; }
        return name + " = " + kind + " ptr " + operand + "\n";
    }
    if (node.declaredType->isFunction) {
        if (node.children[0]->type == NodeType::Identifier &&
            resolveName(node.children[0]->token.text, node.children[0]->qualifiers).kind == BindingKind::Variable) {
            throw error(node.children[0]->token, "Global initializer cannot reference a variable");
        }
        Value value = emitFunctionValue(*node.children[0]);
        std::string initializer = value.operand;
        value.operand = name;
        globals_.emplace(symbol, Variable{std::move(value), node.mutableVariable, true, &node});
        std::string kind = "constant ";
        if (node.mutableVariable) {
            kind = "global ";
        }
        return name + " = " + kind + "ptr " + initializer + "\n";
    }
    Type type = node.declaredType;
    if (containsObject(*type)) {
        if (needsDestruction(*type)) { throw error(node.token, "Destructible globals are not supported"); }
        Value value{valueType(*type), name};
        value.arrayType = type;
        value.writable = node.mutableVariable;
        globals_.emplace(symbol, Variable{value, node.mutableVariable, true, &node});
        globalObjectInitializers_.push_back(&node);
        return name + " = global " + llvmType(*type) + " zeroinitializer\n";
    }
    if (needsDestruction(*type)) { throw error(node.token, "Destructible globals are not supported"); }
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
    if (type->declaration || type->pointee) { value.arrayType = type; }
    if (type->element) {
        value = {ValueType::Array, name, std::nullopt, type, node.mutableVariable};
    }
    if (node.mutableVariable) {
        value.constant.reset();
        value.floatingConstant.reset();
    }
    globals_.emplace(symbol, Variable{std::move(value), node.mutableVariable, true, &node, nullptr, node.constantVariable});
    std::string kind = "constant ";
    if (node.mutableVariable) {
        kind = "global ";
    }
    return name + " = " + kind + llvmType(*type) + " " + initializer + "\n";
}

void Assembler::initializeGlobals() {
    auto previous = currentNamespace_;
    bool wasInitializing = initializingFields_;
    initializingFields_ = true;
    for (const ASTNode* node : globalObjectInitializers_) {
        currentNamespace_ = declarationScopes_.at(node);
        std::string address = "@" + irNames_.at(node);
        const Type& type = node->declaredType;
        if (type->element) { initializeArray(*node->children[0], *type, address); }
        else {
            std::string target = constructionTarget_;
            constructionTarget_ = address;
            Value value{ValueType::Void, ""};
            if (node->children[0]->type == NodeType::ArrayInitializer) {
                value = construct(type, node->token, node->children[0]->children, true);
            }
            else { value = emitExpression(*node->children[0], ValueType::Object); }
            constructionTarget_ = target;
            if (!matches(value, *type) || value.operand != address) {
                throw error(node->token, "Global object requires direct construction");
            }
        }
        destroyTemporaries();
    }
    currentNamespace_ = previous;
    initializingFields_ = wasInitializing;
}

std::runtime_error Assembler::error(const Token& token, const std::string& message) {
    std::string location;
    if (!token.sourcePath.empty()) {
        location = token.sourcePath + ":";
    }
    location += std::to_string(token.line) + ":" + std::to_string(token.column);
    return std::runtime_error(message + " at " + location);
}

std::string Assembler::registerName() { return "%v" + std::to_string(nextRegister_++); }

std::string Assembler::blockName() { return "block" + std::to_string(nextBlock_++); }

void Assembler::startBlock(const std::string& name) {
    currentBlock_ = name;
    terminated_ = false;
    output_ << name << ":\n";
}

void Assembler::branch(const std::string& destination) {
    output_ << "    br label %" << destination << "\n";
    terminated_ = true;
}

Assembler::Binding Assembler::resolveName(const std::string& name, const std::vector<Token>& qualifiers) const {
    if (qualifiers.empty() && !initializingFields_) {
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
    }
    const Symbol* symbol = symbols_.lookup(*currentNamespace_, qualifiers, Token{Identifier, name, 0, 0});
    if (symbol && !symbols_.accessible(*symbol, *currentNamespace_)) {
        throw std::runtime_error("Inaccessible symbol '" + name + "'");
    }
    if (symbol && symbol->kind == SymbolKind::Type) {
        return {BindingKind::Type, nullptr, {nullptr, ""}, symbol};
    }
    if (symbol && symbol->kind == SymbolKind::EnumMember) {
        return {BindingKind::EnumMember, nullptr, {nullptr, ""}, symbol};
    }
    if (symbol && symbol->owner->declaration && symbol->owner->declaration->type != NodeType::EnumDefinition) {
        if (symbol->kind == SymbolKind::Variable) { return {BindingKind::Field, nullptr, {nullptr, ""}, symbol}; }
        if (symbol->kind == SymbolKind::Function) { return {BindingKind::Method, nullptr, {nullptr, ""}, symbol}; }
    }
    if (symbol && symbol->kind == SymbolKind::Function) {
        return {BindingKind::Function, nullptr, {symbol->declaration, symbol->irName}};
    }
    if (symbol && symbol->kind == SymbolKind::Variable) {
        auto global = globals_.find(symbol->irName);
        if (global != globals_.end()) {
            return {BindingKind::Variable, &global->second};
        }
    }
    return {};
}

bool Assembler::matches(const Value& value, const TypeInfo& type) const {
    if (type.pointee) {
        if (value.type == ValueType::Null) { return true; }
        if (value.type == ValueType::Pointer && value.operand == "null") { return true; }
        if (value.type == ValueType::Pointer && !value.arrayType) { return true; }
        if (value.type != ValueType::Pointer || !value.arrayType || !value.arrayType->pointee) { return false; }
        if (type.pointeeMutable && !value.arrayType->pointeeMutable) { return false; }
        return TypeHandler::equal(*type.pointee, *value.arrayType->pointee);
    }
    if (value.type != valueType(type)) { return false; }
    if (type.element || type.declaration) {
        return value.arrayType && TypeHandler::equal(*value.arrayType, type);
    }
    return true;
}

std::string Assembler::valueLLVM(const Value& value) const {
    if (value.type == ValueType::Pointer || value.type == ValueType::Null) { return "ptr"; }
    if ((value.type == ValueType::Object || value.type == ValueType::Enum || value.type == ValueType::Array) && value.arrayType) {
        return llvmType(*value.arrayType);
    }
    return scalarType(value.type);
}

Assembler::Value Assembler::enumValue(const Symbol& symbol, const Token& token) {
    const ASTNode* owner = symbol.owner->declaration;
    if (!owner || owner->type != NodeType::EnumDefinition || owner->functionEnum) {
        throw error(token, "Expected an integer enum member");
    }
    auto found = enumValues_.find(symbol.declaration);
    if (found == enumValues_.end()) { throw error(token, "Enum value is not yet available"); }
    return {ValueType::Enum, found->second.str(), found->second, userTypes_.at(owner).type};
}

Assembler::FunctionSymbol Assembler::enumFunction(const Symbol& symbol, const Token& token) {
    const ASTNode* owner = symbol.owner->declaration;
    if (!owner || !owner->functionEnum || symbol.declaration->children.empty()) {
        throw error(token, "Expected a function enum member");
    }
    const ASTNode* expression = symbol.declaration->children[0].get();
    auto found = enumFunctions_.find(expression);
    if (found != enumFunctions_.end()) { return found->second; }
    std::string name = "c4r.enum." + irNames_.at(owner) + "." + symbol.declaration->token.text;
    FunctionSymbol function{expression, name};
    enumFunctions_.emplace(expression, function);
    declarationScopes_[expression] = symbol.owner;
    pendingFunctions_.push_back({expression, name, {}});
    return function;
}

std::string Assembler::addStringLiteral(const std::string& value) {
    std::string name = "@.c4r.literal." + std::to_string(nextStringLiteral_++);
    literalGlobals_ << name << " = private unnamed_addr constant [" << value.size() << " x i8] c\"";
    constexpr char digits[] = "0123456789ABCDEF";
    for (unsigned char byte : value) {
        literalGlobals_ << "\\" << digits[byte >> 4] << digits[byte & 0x0F];
    }
    literalGlobals_ << "\", align 1\n";
    return "getelementptr inbounds ([" + std::to_string(value.size()) + " x i8], ptr " + name + ", i64 0, i64 0)";
}

void Assembler::emitPrintValue(const ASTNode& node) {
    if (node.type == NodeType::StringLiteral || node.type == NodeType::CStringLiteral) {
        std::string bytes;
        try {
            TokenType type = node.type == NodeType::CStringLiteral ? CString : String;
            bytes = decodeString(node.token.text, type);
        }
        catch (const std::runtime_error& exception) {
            throw error(node.token, exception.what());
        }
        if (node.type == NodeType::CStringLiteral && !bytes.empty()) { bytes.pop_back(); }
        std::string pointer = addStringLiteral(bytes);
        output_ << "    call void @c4r_print_bytes(ptr " << pointer << ", i64 " << bytes.size() << ")\n";
        return;
    }
    if (node.type == NodeType::FormatStringLiteral) {
        for (const auto& part : node.children) {
            if (part->type == NodeType::StringSegment) {
                std::string source = "\"" + part->token.text + "\"";
                std::string bytes;
                try { bytes = decodeString(source, String); }
                catch (const std::runtime_error& exception) { throw error(part->token, exception.what()); }
                std::string pointer = addStringLiteral(bytes);
                output_ << "    call void @c4r_print_bytes(ptr " << pointer << ", i64 " << bytes.size() << ")\n";
            }
            else { emitPrintValue(*part); }
        }
        return;
    }
    Value value = emitExpression(node);
    if (value.type == ValueType::Array && value.arrayType && value.arrayType->isList &&
        value.arrayType->element->isList && value.arrayType->element->element &&
        value.arrayType->element->element->scalar == ValueType::Int8) {
        std::string handle = registerName();
        output_ << "    " << handle << " = load ptr, ptr " << value.operand << "\n";
        output_ << "    call void @c4r_print_codepoint_list(ptr " << handle << ")\n";
        return;
    }
    if (value.type == ValueType::Array && value.arrayType && value.arrayType->isList &&
        !value.arrayType->element->element && value.arrayType->element->scalar == ValueType::Int8) {
        std::string handle = registerName();
        output_ << "    " << handle << " = load ptr, ptr " << value.operand << "\n";
        output_ << "    call void @c4r_print_unichar(ptr " << handle << ")\n";
        return;
    }
    if (value.type == ValueType::Bool) {
        std::string boolean = registerName();
        output_ << "    " << boolean << " = zext i1 " << value.operand << " to i32\n";
        output_ << "    call void @c4r_print_bool(i32 " << boolean << ")\n";
    }
    else if (value.type == ValueType::Float || value.type == ValueType::Double) {
        std::string number = value.operand;
        if (value.type == ValueType::Float) {
            number = registerName();
            output_ << "    " << number << " = fpext float " << value.operand << " to double\n";
        }
        output_ << "    call void @c4r_print_f64(double " << number << ")\n";
    }
    else if (value.type == ValueType::UniChar || value.type == ValueType::Int8) {
        const auto& type = TypeHandler::get(value.type);
        std::string codepoint = value.operand;
        if (type.bits < 32) {
            codepoint = registerName();
            output_ << "    " << codepoint << " = " << (type.isSigned ? "sext" : "zext") << " "
                    << type.llvm << " " << value.operand << " to i32\n";
        }
        output_ << "    call void @c4r_print_codepoint(i32 " << codepoint << ")\n";
    }
    else if (TypeHandler::integer(value.type)) {
        const auto& type = TypeHandler::get(value.type);
        std::string integer = value.operand;
        if (type.bits < 64) {
            integer = registerName();
            output_ << "    " << integer << " = " << (type.isSigned ? "sext" : "zext") << " "
                    << type.llvm << " " << value.operand << " to i64\n";
        }
        output_ << "    call void @" << (type.isSigned ? "c4r_print_i64" : "c4r_print_u64")
                << "(i64 " << integer << ")\n";
    }
    else {
        throw error(node.token, "print does not support this type");
    }
}

Assembler::Value Assembler::emitInput(const ASTNode& node, std::optional<ValueType> expected) {
    requireStandard(node.token, "input");
    if (!expected) { throw error(node.token, "input requires an expected type"); }
    if (node.children.size() > 1) { throw error(node.token, "input accepts at most one prompt"); }
    if (!node.children.empty()) {
        const ASTNode& prompt = *node.children[0];
        if (prompt.type != NodeType::StringLiteral && prompt.type != NodeType::CStringLiteral && prompt.type != NodeType::FormatStringLiteral) {
            throw error(prompt.token, "input prompt must be a string literal");
        }
        emitPrintValue(prompt);
    }
    if (*expected == ValueType::Array) {
        auto element = std::make_shared<TypeInfo>();
        element->element = std::make_shared<TypeInfo>();
        element->element->scalar = ValueType::Int8;
        element->isList = true;
        auto type = std::make_shared<TypeInfo>();
        type->element = element;
        type->isList = true;
        std::string storage = registerName();
        std::string handle = registerName();
        allocations_ << "    " << storage << " = alloca ptr\n";
        output_ << "    " << handle << " = call ptr @c4r_input_string()\n";
        output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
        Value value{ValueType::Array, storage, std::nullopt, type, false};
        value.temporary = true;
        temporaries_.push_back(value);
        return value;
    }
    if (TypeHandler::floating(*expected)) {
        std::string wide = registerName();
        output_ << "    " << wide << " = call double @c4r_input_f64()\n";
        if (*expected == ValueType::Double) { return {*expected, wide}; }
        std::string value = registerName();
        output_ << "    " << value << " = fptrunc double " << wide << " to float\n";
        return {*expected, value};
    }
    if (*expected == ValueType::Bool) {
        std::string wide = registerName();
        output_ << "    " << wide << " = call i64 @c4r_input_i64(i64 0, i64 1)\n";
        std::string value = registerName();
        output_ << "    " << value << " = trunc i64 " << wide << " to i1\n";
        return {*expected, value};
    }
    if (!TypeHandler::integer(*expected)) { throw error(node.token, "input does not support this type"); }
    const auto& type = TypeHandler::get(*expected);
    if (type.isSigned) {
        BigInteger limit = BigInteger::power(2, type.bits - 1);
        std::string value = registerName();
        output_ << "    " << value << " = call i64 @c4r_input_i64(i64 " << (-limit).str() << ", i64 " << (limit - 1).str() << ")\n";
        if (type.bits == 64) { return {*expected, value}; }
        std::string narrowed = registerName();
        output_ << "    " << narrowed << " = trunc i64 " << value << " to " << type.llvm << "\n";
        return {*expected, narrowed};
    }
    BigInteger maximum = BigInteger::power(2, type.bits) - 1;
    std::string value = registerName();
    output_ << "    " << value << " = call i64 @c4r_input_u64(i64 " << maximum.str() << ")\n";
    if (type.bits == 64) { return {*expected, value}; }
    std::string narrowed = registerName();
    output_ << "    " << narrowed << " = trunc i64 " << value << " to " << type.llvm << "\n";
    return {*expected, narrowed};
}

Assembler::Value Assembler::emitMethodCall(const ASTNode& node) {
    Value object = emitExpression(*node.receiver);
    if (object.type == ValueType::Array && object.arrayType && object.arrayType->isList) {
        requireStandard(node.token, "List");
        bool mutating = node.token.text == "push" || node.token.text == "pop" || node.token.text == "remove";
        if (mutating && !object.writable) {
            throw error(node.token, "Mutating List method requires a mutable variable");
        }
        std::string handle = registerName();
        output_ << "    " << handle << " = load ptr, ptr " << object.operand << "\n";
        const Type& elementType = object.arrayType->element;
        if (node.token.text == "size" || node.token.text == "capacity") {
            if (!node.children.empty()) { throw error(node.token, "List query takes no arguments"); }
            std::string result = registerName();
            std::string function = node.token.text == "size" ? "c4r_list_size" : "c4r_list_capacity";
            std::string wide = registerName();
            output_ << "    " << wide << " = call i64 @" << function << "(ptr " << handle << ")\n";
            output_ << "    " << result << " = trunc i64 " << wide << " to i32\n";
            return {ValueType::Int, result};
        }
        if (node.token.text == "push") {
            if (node.children.size() != 1) { throw error(node.token, "List.push expects one argument"); }
            Value value = emitExpression(*node.children[0], valueType(*elementType));
            if (!matches(value, *elementType)) { throw error(node.token, "List element type mismatch"); }
            std::string address = registerName();
            allocations_ << "    " << address << " = alloca " << llvmType(*elementType) << "\n";
            if (value.type == ValueType::Object || (value.type == ValueType::Array && !elementType->isList)) {
                throw error(node.token, "List.push for aggregate elements is not supported yet");
            }
            std::string operand = value.operand;
            if (value.type == ValueType::Array && elementType->isList) {
                operand = registerName();
                output_ << "    " << operand << " = load ptr, ptr " << value.operand << "\n";
            }
            output_ << "    store " << llvmType(*elementType) << " " << operand << ", ptr " << address << "\n";
            output_ << "    call void @c4r_list_push(ptr " << handle << ", ptr " << address << ")\n";
            return {ValueType::Void, ""};
        }
        if (node.token.text == "pop") {
            if (!node.children.empty()) { throw error(node.token, "List.pop takes no arguments"); }
            std::string address = registerName();
            std::string succeeded = registerName();
            allocations_ << "    " << address << " = alloca " << llvmType(*elementType) << "\n";
            output_ << "    " << succeeded << " = call i1 @c4r_list_pop(ptr " << handle << ", ptr " << address << ")\n";
            std::string validBlock = blockName();
            std::string trapBlock = blockName();
            output_ << "    br i1 " << succeeded << ", label %" << validBlock << ", label %" << trapBlock << "\n";
            startBlock(trapBlock);
            needsTrap_ = true;
            output_ << "    call void @llvm.trap()\n    unreachable\n";
            startBlock(validBlock);
            if (elementType->isList || elementType->declaration || elementType->element) {
                Value value{ValueType::Array, address, std::nullopt, elementType, false};
                if (needsDestruction(*elementType)) {
                    value.temporary = true;
                    temporaries_.push_back(value);
                }
                return value;
            }
            std::string result = registerName();
            output_ << "    " << result << " = load " << llvmType(*elementType) << ", ptr " << address << "\n";
            return {valueType(*elementType), result};
        }
        if (node.token.text == "remove") {
            if (node.children.size() != 1) { throw error(node.token, "List.remove expects one index"); }
            Value index = emitExpression(*node.children[0]);
            if (!TypeHandler::integer(index.type)) { throw error(node.token, "List index must be an integer"); }
            std::string indexOperand = index.operand;
            if (TypeHandler::get(index.type).bits < 64) {
                indexOperand = registerName();
                const auto& scalar = TypeHandler::get(index.type);
                output_ << "    " << indexOperand << " = " << (scalar.isSigned ? "sext" : "zext") << " "
                        << scalar.llvm << " " << index.operand << " to i64\n";
            }
            std::string removed = registerName();
            output_ << "    " << removed << " = call i1 @c4r_list_remove(ptr " << handle << ", i64 " << indexOperand << ")\n";
            std::string validBlock = blockName();
            std::string trapBlock = blockName();
            output_ << "    br i1 " << removed << ", label %" << validBlock << ", label %" << trapBlock << "\n";
            startBlock(trapBlock);
            needsTrap_ = true;
            output_ << "    call void @llvm.trap()\n    unreachable\n";
            startBlock(validBlock);
            return {ValueType::Void, ""};
        }
        throw error(node.token, "Unknown List method '" + node.token.text + "'");
    }
    if (object.type != ValueType::Object || !object.arrayType) { throw error(node.token, "Method requires an object"); }
    const auto& info = userTypes_.at(object.arrayType->declaration);
    const Symbol* symbol = symbols_.lookup(*info.scope, {}, node.token);
    if (!symbol || symbol->owner != info.scope || symbol->kind != SymbolKind::Function) {
        throw error(node.token, "Unknown method '" + node.token.text + "'");
    }
    if (!symbols_.accessible(*symbol, *currentNamespace_)) { throw error(node.token, "Method is inaccessible"); }
    const ASTNode* method = symbol->declaration;
    if (analysisPass_ && (object.operand == selfAddress_ || selfDerived_.contains(object.operand)) && methodOwners_.contains(currentFunction_)) {
        methodCalls_.emplace_back(currentFunction_, method);
    }
    if (!analysisPass_ && mutatingMethods_.contains(method) && !object.writable) {
        throw error(node.token, "Mutating method requires a mutable object");
    }
    Value result = emitFunctionCall(*method, "@" + methodSymbols_.at(method), node.token, node.children, false, node.typeArguments, object.operand);
    if (result.type == ValueType::Pointer && object.origin == Origin::Local) {
        if (result.origin == Origin::Local && result.lifetime != object.lifetime) {
            result.lifetime = nullptr;
        }
        else { result.lifetime = object.lifetime; }
        result.origin = Origin::Local;
    }
    return result;
}

[[noreturn]] void Assembler::captureError(const Token& token) const {
    throw std::runtime_error("Error: Accessing outer variable '" + token.text + "' requires an explicit capture.");
}

Assembler::Variable Assembler::findVariable(const ASTNode& node) const {
    const ASTNode* target = &node;
    while (target->type == NodeType::Index) {
        target = target->children[0].get();
    }
    Binding binding = resolveName(target->token.text, target->qualifiers);
    if (binding.kind == BindingKind::OuterVariable) {
        captureError(target->token);
    }
    if (binding.kind == BindingKind::Variable) {
        return *binding.variable;
    }
    throw error(target->token, "Undeclared variable '" + target->token.text + "'");
}

std::string Assembler::captureAddress(const ASTNode* declaration, const Token& token) const {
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

Assembler::Value Assembler::emitCall(const ASTNode& call) {
    const auto& token = call.token;
    const auto& arguments = call.children;
    if ((token.text == "error" || token.text == "warning") && call.qualifiers.empty()) {
        requireStandard(token, token.text);
        const std::string message = diagnosticMessage(call);
        if (token.text == "error") {
            throw error(token, message);
        }
        if (!analysisPass_) {
            std::string location;
            if (!token.sourcePath.empty()) {
                location = token.sourcePath + ":";
            }
            location += std::to_string(token.line) + ":" + std::to_string(token.column);
            std::cerr << "warning: " << message << " at " << location << '\n';
        }
        return {ValueType::Void, ""};
    }
    if (token.text == "print" && call.qualifiers.empty()) {
        requireStandard(token, "print");
        if (arguments.size() != 1) { throw error(token, "print expects one argument"); }
        emitPrintValue(*arguments[0]);
        return {ValueType::Void, ""};
    }
    Binding binding = resolveName(token.text, call.qualifiers);
    if (binding.kind == BindingKind::Type) {
        return construct(userTypes_.at(binding.symbol->declaration).type, token, arguments, false);
    }
    if (binding.kind == BindingKind::Method) {
        if (!currentObject_) { throw error(token, "Instance method requires an object"); }
        const ASTNode* method = binding.symbol->declaration;
        if (analysisPass_ && methodOwners_.contains(currentFunction_)) { methodCalls_.emplace_back(currentFunction_, method); }
        return emitFunctionCall(*method, "@" + methodSymbols_.at(method), token, arguments, false, call.typeArguments, selfAddress_);
    }
    if (binding.kind == BindingKind::EnumMember) {
        FunctionSymbol function = enumFunction(*binding.symbol, token);
        return emitFunctionCall(*function.function, "@" + function.symbol, token, arguments, true);
    }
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

Assembler::Value Assembler::emitFunctionCall(const ASTNode& definition, std::string callee, const Token& token,
                       const std::vector<std::unique_ptr<ASTNode>>& arguments, bool direct,
                       const std::vector<std::shared_ptr<TypeInfo>>& types, const std::string& receiver) {
    if (!types.empty() && definition.typeParameters.empty()) {
        throw error(token, "Type arguments require a generic function");
    }
    std::size_t parameterCount = definition.children.size();
    if (!definition.externalC && parameterCount != 0) { --parameterCount; }
    if (arguments.size() != parameterCount) {
        throw error(token, "Function argument count mismatch");
    }
    std::vector<Value> actual;
    std::string destination = constructionTarget_;
    constructionTarget_.clear();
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
        if (value.type == ValueType::Array && !needsDestruction(*value.arrayType)) {
            if (containsObject(*value.arrayType) && !value.temporary) {
                std::string storage = registerName();
                allocations_ << "    " << storage << " = alloca " << llvmType(*value.arrayType) << "\n";
                copyArray(value.arrayType, value.operand, storage, argument->token);
                value.operand = storage;
            }
            value.operand = loadAggregate(value);
        }
        actual.push_back(std::move(value));
    }
    constructionTarget_ = destination;
    const ASTNode* target = &definition;
    if (!definition.typeParameters.empty()) {
        auto instance = instantiate(definition, types, actual, token);
        target = instance.function;
        callee = "@" + instance.symbol;
    }
    const ASTNode& function = *target;
    std::string parameters;
    bool objectResult = valueType(*function.declaredType) == ValueType::Object;
    bool ownedArrayResult = function.declaredType->element && needsDestruction(*function.declaredType);
    std::string resultAddress;
    bool temporaryResult = destination.empty();
    if (objectResult || ownedArrayResult) {
        resultAddress = destination;
        if (resultAddress.empty()) {
            resultAddress = registerName();
            allocations_ << "    " << resultAddress << " = alloca " << llvmType(*function.declaredType) << "\n";
        }
        parameters = "ptr " + resultAddress;
    }
    if (!receiver.empty()) {
        if (!parameters.empty()) { parameters += ", "; }
        parameters += "ptr " + receiver;
    }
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
        if (!matches(value, expected)) {
            throw error(arguments[i]->token, "Function argument type mismatch");
        }
        if (!parameters.empty()) {
            parameters += ", ";
        }
        if (expected.isList) {
            std::string handle = registerName();
            std::string address = registerName();
            output_ << "    " << handle << " = load ptr, ptr " << value.operand << "\n";
            output_ << "    call void @c4r_list_retain(ptr " << handle << ")\n";
            allocations_ << "    " << address << " = alloca ptr\n";
            output_ << "    store ptr " << handle << ", ptr " << address << "\n";
            parameters += "ptr " + address;
            consumeTemporary(value);
            continue;
        }
        if (value.type == ValueType::Object || (value.type == ValueType::Array && needsDestruction(expected))) {
            std::string address = value.operand;
            if (!value.temporary) {
                if (value.type != ValueType::Object || needsDestruction(expected)) {
                    throw error(arguments[i]->token, "Named object cannot be copied into an argument");
                }
                address = registerName();
                allocations_ << "    " << address << " = alloca " << llvmType(expected) << "\n";
                copyObject(function.children[i]->declaredType, value, arguments[i]->token, address);
            }
            parameters += "ptr " + address;
            consumeTemporary(value);
        }
        else { parameters += llvmType(expected) + " " + value.operand; }
    }
    invalidatePointerFacts();
    if (objectResult || ownedArrayResult) {
        if (resultAddress == replacementTarget_ && !resultAddress.empty()) { destroy(*function.declaredType, resultAddress); }
        output_ << "    call void " << callee << "(" << parameters << ")\n";
        Value value{valueType(*function.declaredType), resultAddress};
        value.arrayType = function.declaredType;
        value.temporary = temporaryResult;
        if (temporaryResult) { value.origin = Origin::Local; }
        if (temporaryResult && needsDestruction(*value.arrayType)) { temporaries_.push_back(value); }
        return value;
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
        Value value{ValueType::Array, address, std::nullopt, type};
        value.temporary = true;
        value.origin = Origin::Local;
        return value;
    }
    Value value{valueType(*type), result};
    if (type->declaration || type->pointee) { value.arrayType = type; }
    if (type->pointee) {
        for (const auto& argument : actual) {
            if (argument.type != ValueType::Pointer || argument.origin != Origin::Local) { continue; }
            if (value.origin != Origin::Local) {
                value.origin = Origin::Local;
                value.lifetime = argument.lifetime;
            }
            else if (value.lifetime != argument.lifetime) { value.lifetime = nullptr; }
        }
    }
    return value;
}

Assembler::Value Assembler::readVariable(const Variable& variable) {
    Value value = variable.value;
    if (value.type == ValueType::Pointer) {
        auto fact = pointerFacts_.find(variable.declaration);
        if (fact != pointerFacts_.end()) {
            value.nonnull = fact->second.nonnull;
            value.origin = fact->second.origin;
            value.pointsTo = fact->second.pointsTo;
            value.lifetime = fact->second.lifetime;
        }
        else { value.nonnull = false; value.origin = Origin::Unknown; }
    }
    if (value.type == ValueType::Object || value.type == ValueType::Array) {
        value.origin = Origin::Local;
        value.lifetime = variable.declaration;
        if (!variable.owner) { value.origin = Origin::External; }
    }
    if (variable.value.type == ValueType::Array || variable.value.type == ValueType::Object) {
        return value;
    }
    if (!variable.isMutable && !variable.stored) { return value; }
    std::string result = registerName();
    if (variable.value.type == ValueType::Function) {
        output_ << "    " << result << " = load ptr, ptr " << variable.value.operand << "\n";
        value.operand = std::move(result);
        return value;
    }
    output_ << "    " << result << " = load " << valueLLVM(variable.value) << ", ptr " << variable.value.operand << "\n";
    value.operand = std::move(result);
    return value;
}

std::string Assembler::loadAggregate(const Value& array) {
    auto result = registerName();
    output_ << "    " << result << " = load " << llvmType(*array.arrayType) << ", ptr " << array.operand << "\n";
    return result;
}

Assembler::ValueType Assembler::valueType(const TypeInfo& type) {
    if (type.pointee) { return ValueType::Pointer; }
    if (type.declaration) {
        if (type.userEnum) { return ValueType::Enum; }
        return ValueType::Object;
    }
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

std::string Assembler::scalarType(ValueType type) {
    return std::string(TypeHandler::get(type).llvm);
}

std::string Assembler::llvmType(const TypeInfo& type) const {
    if (type.pointee) { return "ptr"; }
    if (type.isList) { return "ptr"; }
    if (type.declaration) {
        if (type.userEnum) {
            const ASTNode* declaration = type.declaration;
            if (declaration->functionEnum) { return "ptr"; }
            return llvmType(*declaration->declaredType);
        }
        return "%c4r.type." + type.userName;
    }
    if (!type.element || type.isList) {
        return scalarType(valueType(type));
    }
    return "[" + std::to_string(type.length) + " x " + llvmType(*type.element) + "]";
}

std::size_t Assembler::typeSize(const TypeInfo& type) const {
    if (type.pointee || type.isList || type.declaration) { return sizeof(void*); }
    if (type.element) { return type.length * typeSize(*type.element); }
    unsigned bits = TypeHandler::get(valueType(type)).bits;
    return (bits + 7) / 8;
}

Assembler::ElementAddress Assembler::emitIndexAddress(const ASTNode& node) {
    Value base = emitExpression(*node.children[0]);
    if (base.type != ValueType::Array) {
        throw error(node.token, "Cannot index a non-array value");
    }
    Value index = emitExpression(*node.children[1]);
    if (!TypeHandler::integer(index.type)) {
        throw error(node.token, "Array index must be an integer");
    }
    if (base.arrayType->isList) {
        const auto& indexType = TypeHandler::get(index.type);
        std::string indexOperand = index.operand;
        if (indexType.bits < 64) {
            indexOperand = registerName();
            output_ << "    " << indexOperand << " = " << (indexType.isSigned ? "sext" : "zext") << " "
                    << indexType.llvm << " " << index.operand << " to i64\n";
        }
        std::string handle = registerName();
        std::string size = registerName();
        std::string valid = registerName();
        std::string validBlock = blockName();
        std::string trapBlock = blockName();
        output_ << "    " << handle << " = load ptr, ptr " << base.operand << "\n";
        output_ << "    " << size << " = call i64 @c4r_list_size(ptr " << handle << ")\n";
        output_ << "    " << valid << " = icmp ult i64 " << indexOperand << ", " << size << "\n";
        output_ << "    br i1 " << valid << ", label %" << validBlock << ", label %" << trapBlock << "\n";
        startBlock(trapBlock);
        needsTrap_ = true;
        output_ << "    call void @llvm.trap()\n    unreachable\n";
        startBlock(validBlock);
        std::string address = registerName();
        output_ << "    " << address << " = call ptr @c4r_list_at(ptr " << handle << ", i64 " << indexOperand << ")\n";
        return {base.arrayType->element, address, base.writable, nullptr, base.origin, nullptr, base.lifetime};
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
    if (base.operand == selfAddress_ || selfDerived_.contains(base.operand)) { selfDerived_.insert(address); }
    return {base.arrayType->element, address, base.writable, nullptr, base.origin, nullptr, base.lifetime};
}

Assembler::Value Assembler::dereference(const ASTNode& node) {
    Value pointer = emitExpression(*node.children[0]);
    if (pointer.type != ValueType::Pointer || !pointer.arrayType || !pointer.arrayType->pointee) {
        throw error(node.token, "Dereference requires a pointer");
    }
    if (!pointer.nonnull && !pointer.uncheckedAllowed && !acknowledged_) {
        throw error(node.token, "Pointer must be checked against nullptr before dereference");
    }
    if (pointer.origin == Origin::Local) {
        bool alive = false;
        for (const auto& scope : scopes_) {
            for (const auto& [name, variable] : scope) {
                if (pointer.lifetime && variable.declaration == pointer.lifetime) { alive = true; }
            }
        }
        if (!alive) { throw error(node.token, "Pointer refers to an object outside its lifetime"); }
    }
    return pointer;
}

Assembler::PointerFacts Assembler::mergePointerFacts(const PointerFacts& left, const PointerFacts& right) {
    PointerFacts result;
    for (const auto& [declaration, fact] : left) {
        auto found = right.find(declaration);
        if (found == right.end()) { continue; }
        PointerFact merged;
        merged.nonnull = fact.nonnull && found->second.nonnull;
        if (fact.origin == found->second.origin) { merged.origin = fact.origin; }
        else if (fact.origin == Origin::Local || found->second.origin == Origin::Local) { merged.origin = Origin::Local; }
        if (fact.pointsTo == found->second.pointsTo) { merged.pointsTo = fact.pointsTo; }
        if (fact.lifetime == found->second.lifetime) { merged.lifetime = fact.lifetime; }
        result.emplace(declaration, merged);
    }
    return result;
}

void Assembler::invalidatePointerFacts() {
    nonnullMemory_.clear();
    for (auto& [declaration, fact] : pointerFacts_) {
        if (declarationScopes_.contains(declaration)) {
            fact = {false, Origin::External};
        }
        else if (addressTaken_.contains(declaration)) {
            fact.nonnull = false;
            fact.pointsTo = nullptr;
        }
    }
}

std::string Assembler::pointerPath(const ASTNode& node) const {
    if (node.type == NodeType::Identifier) {
        Binding binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::Variable && binding.variable->declaration) {
            return std::to_string(reinterpret_cast<std::uintptr_t>(binding.variable->declaration));
        }
        if (binding.kind == BindingKind::Field && currentObject_) {
            return "self." + node.token.text;
        }
        return {};
    }
    if (node.type == NodeType::MemberAccess || node.type == NodeType::Index || node.type == NodeType::UnaryExpression) {
        std::string base = pointerPath(*node.children[0]);
        if (base.empty()) { return {}; }
        if (node.type == NodeType::MemberAccess) { return base + "." + node.token.text; }
        if (node.type == NodeType::Index && node.children[1]->type == NodeType::IntegerLiteral) {
            return base + "[" + node.children[1]->token.text + "]";
        }
        if (node.type == NodeType::UnaryExpression && node.token.text == "*") { return "*(" + base + ")"; }
    }
    return {};
}

void Assembler::applyMemoryFact(const ASTNode& node, Value& value) const {
    if (value.type != ValueType::Pointer) { return; }
    std::string path = pointerPath(node);
    if (!path.empty() && nonnullMemory_.contains(path)) { value.nonnull = true; }
}

bool Assembler::conditionMayCall(const ASTNode& node) const {
    if (node.type == NodeType::FunctionCall || node.type == NodeType::MethodCall ||
        node.type == NodeType::FunctionExpression) { return true; }
    if (node.type == NodeType::Identifier) {
        Binding binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::Function || binding.kind == BindingKind::Method ||
            (binding.kind == BindingKind::Variable && binding.variable->value.type == ValueType::Function)) { return true; }
        if (binding.kind == BindingKind::EnumMember && binding.symbol->owner->declaration->functionEnum) { return true; }
    }
    for (const auto& child : node.children) {
        if (conditionMayCall(*child)) { return true; }
    }
    return false;
}

void Assembler::refinePointers(const ASTNode& condition, bool truth) {
    if (condition.type == NodeType::BinaryExpression && condition.token.text == "&&" && truth) {
        refinePointers(*condition.children[0], true);
        if (conditionMayCall(*condition.children[1])) { invalidatePointerFacts(); }
        refinePointers(*condition.children[1], true);
        return;
    }
    if (condition.type != NodeType::ChainedComparison || condition.operators.size() != 1) { return; }
    const auto& op = condition.operators[0].text;
    if (op != "==" && op != "!=") { return; }
    const ASTNode* name = condition.children[0].get();
    const ASTNode* null = condition.children[1].get();
    if (name->type == NodeType::NullLiteral) { std::swap(name, null); }
    if (null->type != NodeType::NullLiteral) { return; }
    if (name->type != NodeType::Identifier) {
        std::string path = pointerPath(*name);
        if (!path.empty()) {
            bool nonnull = truth;
            if (op == "==") { nonnull = !truth; }
            if (nonnull) { nonnullMemory_.insert(path); }
            else { nonnullMemory_.erase(path); }
        }
        return;
    }
    Binding binding = resolveName(name->token.text, name->qualifiers);
    if (binding.kind == BindingKind::Field) {
        std::string path = pointerPath(*name);
        bool nonnull = truth;
        if (op == "==") { nonnull = !truth; }
        if (nonnull) { nonnullMemory_.insert(path); }
        else { nonnullMemory_.erase(path); }
        return;
    }
    if (binding.kind != BindingKind::Variable || binding.variable->value.type != ValueType::Pointer ||
        !binding.variable->declaration) { return; }
    auto& fact = pointerFacts_[binding.variable->declaration];
    if (!binding.variable->owner) { fact.origin = Origin::External; }
    if (op == "!=") { fact.nonnull = truth; }
    else { fact.nonnull = !truth; }
}

Assembler::ElementAddress Assembler::emitAddress(const ASTNode& node) {
    if (node.type == NodeType::UnaryExpression && node.token.text == "ack") {
        if (node.children[0]->type != NodeType::UnaryExpression || node.children[0]->token.text != "*") {
            throw error(node.token, "ack assignment requires a dereference");
        }
        bool previous = acknowledged_;
        acknowledged_ = true;
        auto address = emitAddress(*node.children[0]);
        acknowledged_ = previous;
        return address;
    }
    if (node.type == NodeType::Identifier) {
        Binding binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::Field && currentObject_) {
            Value self{ValueType::Object, selfAddress_};
            self.arrayType = userTypes_.at(currentObject_).type;
            self.writable = true;
            self.origin = Origin::Parameter;
            auto field = fieldAddress(self, node.token);
            field.origin = self.origin;
            return field;
        }
        if (binding.kind != BindingKind::Variable) { throw error(node.token, "Address requires a variable"); }
        const Variable& variable = *binding.variable;
        if (analysisPass_ && variable.declaration) { addressTaken_.insert(variable.declaration); }
        Type type = variable.declaration ? variable.declaration->declaredType : nullptr;
        if (!type || type->inferred) {
            type = variable.value.arrayType;
            if (!type) {
                type = std::make_shared<TypeInfo>();
                type->scalar = variable.value.type;
                type->isBool = variable.value.type == ValueType::Bool;
            }
        }
        if (variable.value.type == ValueType::Function) { throw error(node.token, "Cannot take address of a function variable"); }
        Origin origin = Origin::Local;
        if (!variable.owner) { origin = Origin::External; }
        return {type, variable.value.operand, variable.isMutable, nullptr, origin, variable.declaration, variable.declaration};
    }
    if (node.type == NodeType::Index) { return emitIndexAddress(node); }
    if (node.type == NodeType::MemberAccess) {
        Value object = emitExpression(*node.children[0]);
        auto field = fieldAddress(object, node.token);
        field.origin = object.origin;
        return field;
    }
    if (node.type == NodeType::UnaryExpression && node.token.text == "*") {
        Value pointer = dereference(node);
        return {pointer.arrayType->pointee, pointer.operand, pointer.arrayType->pointeeMutable, nullptr, pointer.origin, pointer.pointsTo, pointer.lifetime};
    }
    throw error(node.token, "Address requires an assignable expression");
}

void Assembler::initializeArray(const ASTNode& initializer, const TypeInfo& type, const std::string& address) {
    if (initializer.type == NodeType::CStringLiteral) {
        std::string bytes;
        try { bytes = decodeString(initializer.token.text, CString); }
        catch (const std::runtime_error& exception) { throw error(initializer.token, exception.what()); }
        if (bytes.size() != type.length || (type.element->scalar != ValueType::UInt8 && type.element->scalar != ValueType::Int8)) {
            throw error(initializer.token, "C string literal does not match the fixed byte array type");
        }
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            std::string element = registerName();
            output_ << "    " << element << " = getelementptr " << llvmType(type) << ", ptr " << address
                    << ", i32 0, i64 " << index << "\n";
            output_ << "    store " << llvmType(*type.element) << " "
                    << static_cast<unsigned int>(static_cast<unsigned char>(bytes[index])) << ", ptr " << element << "\n";
        }
        return;
    }
    if (initializer.type != NodeType::ArrayInitializer) {
        std::string previous = constructionTarget_;
        if (needsDestruction(type)) { constructionTarget_ = address; }
        Value source = emitExpression(initializer);
        constructionTarget_ = previous;
        if (source.type != ValueType::Array || !TypeHandler::equal(*source.arrayType, type)) {
            throw error(initializer.token, "Array initializer type mismatch");
        }
        if (needsDestruction(type)) {
            if (source.operand != address) { throw error(initializer.token, "Copying a destructible array is not permitted"); }
            consumeTemporary(source);
            return;
        }
        if (containsObject(type) && !source.temporary) {
            copyArray(source.arrayType, source.operand, address, initializer.token);
            return;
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
        else if (valueType(*type.element) == ValueType::Object) {
            std::string previous = constructionTarget_;
            constructionTarget_ = elementAddress;
            Value value{ValueType::Void, ""};
            if (element.type == NodeType::ArrayInitializer) {
                value = construct(type.element, element.token, element.children, true);
            }
            else { value = emitExpression(element, ValueType::Object); }
            constructionTarget_ = previous;
            if (!matches(value, *type.element) || value.operand != elementAddress) {
                throw error(element.token, "Object array element requires direct construction");
            }
        }
        else {
            if (element.type == NodeType::ArrayInitializer) {
                throw error(element.token, "Array initializer element type mismatch");
            }
            Value value = emitExpression(element, valueType(*type.element));
            if (!matches(value, *type.element)) {
                throw error(element.token, "Array initializer element type mismatch");
            }
            output_ << "    store " << llvmType(*type.element) << " " << value.operand << ", ptr " << elementAddress << "\n";
        }
    }
}

std::vector<Assembler::LexicalScope> Assembler::snapshotScopes() const {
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

Assembler::FunctionSymbol Assembler::scheduleFunctionExpression(const ASTNode& node) {
    declarationScopes_[&node] = currentNamespace_;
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

bool Assembler::sameSignature(const ASTNode& left, const ASTNode& right) const {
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

Assembler::Value Assembler::emitFunctionValue(const ASTNode& node) {
    FunctionSymbol symbol{nullptr, ""};
    if (node.type == NodeType::FunctionExpression) {
        symbol = scheduleFunctionExpression(node);
    }
    else if (node.type == NodeType::Identifier) {
        Binding binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::EnumMember) {
            symbol = enumFunction(*binding.symbol, node.token);
        }
        else {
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

void Assembler::emitStatements(const ASTNode& node) {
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
        declarationScopes_[child.get()] = currentNamespace_;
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
            std::size_t temporaryDepth = temporaries_.size();
            emitStatement(*child);
            if (!terminated_) { destroyTemporaries(temporaryDepth); }
        }
    }
}

void Assembler::emitBlock(const ASTNode& node) {
    scopes_.emplace_back();
    owners_.emplace_back();
    localFunctions_.emplace_back();
    emitStatements(node);
    if (!terminated_) { destroyScope(owners_.size() - 1); }
    owners_.pop_back();
    localFunctions_.pop_back();
    scopes_.pop_back();
}

void Assembler::emitStatement(const ASTNode& node) {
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
        if (node.declaredType->isList) {
            std::string storage = registerName();
            allocations_ << "    " << storage << " = alloca ptr\n";
            if (node.children.empty()) {
                std::string handle = registerName();
                std::string copyFunction = "null";
                std::string dropFunction = "null";
                if (node.declaredType->element->isList) {
                    copyFunction = "@c4r_list_copy_handle";
                    dropFunction = "@c4r_list_drop_handle";
                }
                output_ << "    " << handle << " = call ptr @c4r_list_create(i64 " << typeSize(*node.declaredType->element)
                        << ", ptr " << copyFunction << ", ptr " << dropFunction << ")\n";
                output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
            }
            else {
                Value initial = emitExpression(*node.children[0], ValueType::Array);
                if (initial.type != ValueType::Array || !initial.arrayType || !TypeHandler::equal(*initial.arrayType, *node.declaredType)) {
                    throw error(node.token, "List initializer type mismatch");
                }
                std::string handle = registerName();
                output_ << "    " << handle << " = load ptr, ptr " << initial.operand << "\n";
                output_ << "    call void @c4r_list_retain(ptr " << handle << ")\n";
                output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
            }
            Value value{ValueType::Array, storage, std::nullopt, node.declaredType, node.mutableVariable};
            Variable variable{value, node.mutableVariable, true, &node, currentFunction_};
            owners_.back().push_back(variable);
            if (analysisPass_) { variableMetadata_.insert_or_assign(&node, variable); }
            scopes_.back().emplace(node.token.text, std::move(variable));
            return;
        }
        if (valueType(*node.declaredType) == ValueType::Object) {
            const Type& type = node.declaredType;
            std::string storage = registerName();
            allocations_ << "    " << storage << " = alloca " << llvmType(*type) << "\n";
            std::string previous = constructionTarget_;
            constructionTarget_ = storage;
            Value value{ValueType::Void, ""};
            if (node.children[0]->type == NodeType::ArrayInitializer) {
                value = construct(type, node.token, node.children[0]->children, true);
            }
            else { value = emitExpression(*node.children[0], ValueType::Object); }
            constructionTarget_ = previous;
            if (value.type == ValueType::Object && value.operand != storage && !value.temporary) {
                value = copyObject(type, value, node.token, storage);
            }
            if (!matches(value, *type) || value.operand != storage) {
                throw error(node.token, "Object initialization requires direct construction or an explicit constructor");
            }
            value.writable = node.mutableVariable;
            value.temporary = false;
            Variable variable{value, node.mutableVariable, true, &node, currentFunction_};
            if (needsDestruction(*type)) { owners_.back().push_back(variable); }
            if (analysisPass_) { variableMetadata_.insert_or_assign(&node, variable); }
            scopes_.back().emplace(node.token.text, std::move(variable));
            return;
        }
        if (node.declaredType->element) {
            std::string storage = registerName();
            allocations_ << "    " << storage << " = alloca " << llvmType(*node.declaredType) << "\n";
            initializeArray(*node.children[0], *node.declaredType, storage);
            Value value{ValueType::Array, storage, std::nullopt, node.declaredType, node.mutableVariable};
            Variable variable{std::move(value), node.mutableVariable, true, &node, currentFunction_};
            if (needsDestruction(*node.declaredType)) { owners_.back().push_back(variable); }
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
        if ((!node.declaredType->inferred && !matches(value, *node.declaredType)) || value.type != declared) {
            throw error(node.token, "Initializer type mismatch");
        }
        if (value.type == ValueType::Null) { throw error(node.token, "Cannot infer a pointer type from nullptr"); }
        if (value.type == ValueType::Pointer) {
            pointerFacts_[&node] = {value.nonnull, value.origin, value.pointsTo, value.lifetime};
            if (!node.declaredType->inferred) { value.arrayType = node.declaredType; }
            value.uncheckedAllowed = false;
        }
        bool stored = node.mutableVariable || requiresAddress(&node);
        if (stored) {
            std::string storage = registerName();
            allocations_ << "    " << storage << " = alloca " << valueLLVM(value) << "\n";
            output_ << "    store " << valueLLVM(value) << " " << value.operand << ", ptr " << storage << "\n";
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
        const ASTNode& target = *node.children[0];
        std::optional<ElementAddress> field;
        if (target.type == NodeType::MemberAccess) {
            Value object = emitExpression(*target.children[0]);
            field = fieldAddress(object, target.token);
            if (analysisPass_ && (object.operand == selfAddress_ || selfDerived_.contains(object.operand)) && methodOwners_.contains(currentFunction_)) {
                mutatingMethods_.insert(currentFunction_);
            }
        }
        else if (target.type == NodeType::Identifier) {
            Binding binding = resolveName(target.token.text, target.qualifiers);
            if (binding.kind == BindingKind::Field && currentObject_) {
                Value self{ValueType::Object, selfAddress_};
                self.arrayType = userTypes_.at(currentObject_).type;
                self.writable = true;
                field = fieldAddress(self, target.token);
                if (analysisPass_ && methodOwners_.contains(currentFunction_)) { mutatingMethods_.insert(currentFunction_); }
            }
        }
        if (!field && target.type != NodeType::Identifier && target.type != NodeType::Index &&
            !(target.type == NodeType::UnaryExpression && (target.token.text == "*" || target.token.text == "ack"))) {
            throw error(node.token, "Assignment requires a variable or array element");
        }
        Variable variable;
        if (field) {
            variable = {{valueType(*field->type), field->address}, field->writable, true};
            if (field->type->declaration || field->type->pointee) { variable.value.arrayType = field->type; }
        }
        else if (target.type == NodeType::Index) {
            ElementAddress element = emitIndexAddress(target);
            if (!element.writable) { throw error(node.token, "Cannot assign to immutable array"); }
            if (element.type->element) { throw error(node.token, "Array assignment is not supported"); }
            variable = {{valueType(*element.type), element.address}, true};
            if (element.type->declaration || element.type->pointee) { variable.value.arrayType = element.type; }
            if (analysisPass_ && selfDerived_.contains(element.address) && methodOwners_.contains(currentFunction_)) {
                mutatingMethods_.insert(currentFunction_);
            }
        }
        else if (target.type == NodeType::UnaryExpression) {
            auto element = emitAddress(target);
            variable = {{valueType(*element.type), element.address, std::nullopt, element.type}, element.writable, true};
            variable.declaration = element.declaration;
            if (element.declaration && !declarationScopes_.contains(element.declaration)) { variable.owner = currentFunction_; }
        }
        else { variable = findVariable(target); }
        if (!variable.isMutable) {
            throw error(node.token, "Cannot assign to immutable variable '" + node.token.text + "'");
        }
        const Token& assignment = node.operators[0];
        std::string address = variable.value.operand;
        bool initializingField = field && currentFunction_->type == NodeType::ConstructorDefinition &&
            selfDerived_.contains(field->address) && !initializedFields_.contains(field->field);
        if (field && currentFunction_->type == NodeType::ConstructorDefinition &&
            selfDerived_.contains(field->address)) {
            if (assignment.text != "=" && !initializedFields_.contains(field->field)) {
                throw error(node.token, "Field is not initialized");
            }
            initializedFields_.insert(field->field);
        }
        if (variable.value.type == ValueType::Array) {
            if (variable.value.arrayType && variable.value.arrayType->isList) {
                if (assignment.text != "=") { throw error(node.token, "List assignment requires '='"); }
                Value value = emitExpression(*node.children[1], ValueType::Array);
                if (!matches(value, *variable.value.arrayType)) { throw error(node.token, "List assignment type mismatch"); }
                std::string newHandle = registerName();
                std::string oldHandle = registerName();
                output_ << "    " << newHandle << " = load ptr, ptr " << value.operand << "\n";
                output_ << "    call void @c4r_list_retain(ptr " << newHandle << ")\n";
                output_ << "    " << oldHandle << " = load ptr, ptr " << address << "\n";
                output_ << "    store ptr " << newHandle << ", ptr " << address << "\n";
                output_ << "    call void @c4r_list_release(ptr " << oldHandle << ")\n";
                return;
            }
            throw error(node.token, "Array assignment is not supported");
        }
        if (variable.value.type == ValueType::Object) {
            if (assignment.text != "=") { throw error(node.token, "Object assignment requires '='"); }
            std::string previousTarget = constructionTarget_;
            std::string previousReplacement = replacementTarget_;
            constructionTarget_ = address;
            if (!initializingField) { replacementTarget_ = address; }
            Value value = emitExpression(*node.children[1], ValueType::Object);
            constructionTarget_ = previousTarget;
            replacementTarget_ = previousReplacement;
            if (!matches(value, *variable.value.arrayType)) { throw error(node.token, "Assignment type mismatch"); }
            if (value.operand != address && node.children[1]->type != NodeType::IfExpression) {
                if (value.temporary) { throw error(node.token, "Object assignment requires direct construction"); }
                copyObject(variable.value.arrayType, value, node.token, address);
            }
            nonnullMemory_.clear();
            return;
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
            nonnullMemory_.clear();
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
        if (variable.value.type == ValueType::Pointer) {
            if (assignment.text != "=" || !variable.value.arrayType || !matches(value, *variable.value.arrayType)) {
                throw error(node.token, "Pointer assignment type mismatch");
            }
            if ((target.type == NodeType::Identifier || target.type == NodeType::UnaryExpression) && variable.owner && variable.declaration) {
                pointerFacts_[variable.declaration] = {value.nonnull, value.origin, value.pointsTo, value.lifetime};
            }
            else {
                if (value.origin != Origin::External) { throw error(node.token, "Cannot store a pointer with local or unknown lifetime here"); }
                invalidatePointerFacts();
            }
        }
        if (variable.value.type == ValueType::Enum && (!value.arrayType || !variable.value.arrayType ||
            !TypeHandler::equal(*value.arrayType, *variable.value.arrayType))) {
            throw error(node.token, "Enum assignment type mismatch");
        }
        output_ << "    store " << valueLLVM(value) << " " << value.operand << ", ptr " << address << "\n";
        nonnullMemory_.clear();
    }
    else if (node.type == NodeType::WhileStatement) {
        std::string conditionBlock = blockName();
        std::string bodyBlock = blockName();
        std::string exitBlock = blockName();
        branch(conditionBlock);
        startBlock(conditionBlock);
        nonnullMemory_.clear();
        for (auto& [declaration, fact] : pointerFacts_) {
            if (declaration->mutableVariable) {
                fact.nonnull = false;
                fact.pointsTo = nullptr;
            }
        }
        Value condition = emitExpression(*node.children[0]);
        if (condition.type != ValueType::Bool) {
            throw error(node.token, "While condition must be bool");
        }
        output_ << "    br i1 " << condition.operand << ", label %" << bodyBlock << ", label %" << exitBlock << "\n";
        startBlock(bodyBlock);
        auto pointersBefore = pointerFacts_;
        refinePointers(*node.children[0], true);
        auto fieldsBefore = initializedFields_;
        bool wasUnreachable = unreachableEvaluation_;
        unreachableEvaluation_ = wasUnreachable || (condition.constant && *condition.constant == 0);
        emitBlock(*node.children[1]);
        initializedFields_ = std::move(fieldsBefore);
        unreachableEvaluation_ = wasUnreachable;
        if (!terminated_) {
            branch(conditionBlock);
        }
        startBlock(exitBlock);
        nonnullMemory_.clear();
        pointerFacts_ = mergePointerFacts(pointersBefore, pointerFacts_);
        refinePointers(*node.children[0], false);
    }
    else if (node.type == NodeType::Return) {
        Value value{ValueType::Void, ""};
        std::string previousTarget = constructionTarget_;
        if ((values_.back().type == ValueType::Object ||
             (values_.back().type == ValueType::Array && currentFunction_->declaredType &&
              needsDestruction(*currentFunction_->declaredType))) && values_.back().target.empty()) {
            constructionTarget_ = "%result";
        }
        if (!node.children.empty()) {
            value = emitExpression(*node.children[0], values_.back().type);
            if (values_.back().type && value.type != *values_.back().type && canWiden(value.type, *values_.back().type)) {
                value = widen(std::move(value), *values_.back().type, node.token);
            }
            if (value.type == ValueType::Void) {
                throw error(node.token, "Void function cannot be used as a value");
            }
        }
        constructionTarget_ = previousTarget;

        auto& scope = values_.back();
        if (scope.type && *scope.type != value.type) {
            throw error(node.token, "Return type mismatch");
        }
        scope.type = value.type;
        if (value.type == ValueType::Pointer) {
            if (scope.typeInfo && value.arrayType && !matches(value, *scope.typeInfo)) {
                throw error(node.token, "Return pointer type mismatch");
            }
            if (!scope.typeInfo && value.arrayType) { scope.typeInfo = value.arrayType; }
            if (scope.target.empty() && value.origin != Origin::External && value.origin != Origin::Parameter) {
                throw error(node.token, "Cannot return a pointer with local or unknown lifetime");
            }
            if (scope.incoming.empty()) {
                scope.origin = value.origin;
                scope.nonnull = value.nonnull;
                scope.lifetime = value.lifetime;
            }
            else {
                if (scope.origin != value.origin) {
                    if (scope.origin == Origin::Local || value.origin == Origin::Local) { scope.origin = Origin::Local; }
                    else { scope.origin = Origin::Unknown; }
                }
                scope.nonnull = scope.nonnull && value.nonnull;
                if (scope.lifetime != value.lifetime) { scope.lifetime = nullptr; }
            }
        }
        if (value.type == ValueType::Enum || value.type == ValueType::Object) {
            if (scope.typeInfo && !TypeHandler::equal(*scope.typeInfo, *value.arrayType)) {
                throw error(node.token, "Return type mismatch");
            }
            scope.typeInfo = value.arrayType;
            if (scope.target.empty() && !matches(value, *currentFunction_->declaredType)) {
                throw error(node.token, "Return type mismatch");
            }
        }
        if (value.type == ValueType::Object) {
            if (!value.temporary && value.operand != "%result" && value.operand != previousTarget &&
                (!node.children.empty() && node.children[0]->type != NodeType::IfExpression)) {
                throw error(node.token, "Named object cannot be copied into a return value");
            }
            consumeTemporary(value);
        }
        if (scope.target.empty() && currentFunction_->type == NodeType::ConstructorDefinition) {
            for (const ASTNode* field : userTypes_.at(currentObject_).fields) {
                if (!initializedFields_.contains(field)) { throw error(field->token, "Field is not initialized"); }
            }
        }
        if (scope.target.empty() && value.type == ValueType::Array && value.arrayType && value.arrayType->isList) {
            if (!TypeHandler::equal(*value.arrayType, *currentFunction_->declaredType)) {
                throw error(node.token, "List return type mismatch");
            }
            std::string handle = registerName();
            output_ << "    " << handle << " = load ptr, ptr " << value.operand << "\n";
            output_ << "    call void @c4r_list_retain(ptr " << handle << ")\n";
            output_ << "    store ptr " << handle << ", ptr %result\n";
        }
        if (scope.target.empty()) {
            destroyTemporaries();
            destroyScope(0);
        }
        else {
            destroyTemporaries(scope.temporaryDepth);
            destroyScope(scope.ownerDepth);
        }
        if (value.type == ValueType::Array) {
            if (!scope.target.empty() || !TypeHandler::equal(*value.arrayType, *currentFunction_->declaredType)) {
                throw error(node.token, "Array return type mismatch");
            }
            if (needsDestruction(*value.arrayType)) {
                if (value.arrayType->isList && scope.target.empty()) {
                    output_ << "    ret void\n";
                    terminated_ = true;
                    return;
                }
                if (value.operand != "%result") { throw error(node.token, "Copying a destructible array is not permitted"); }
                consumeTemporary(value);
                output_ << "    ret void\n";
                terminated_ = true;
                return;
            }
            if (containsObject(*value.arrayType) && !value.temporary) {
                std::string storage = registerName();
                allocations_ << "    " << storage << " = alloca " << llvmType(*value.arrayType) << "\n";
                copyArray(value.arrayType, value.operand, storage, node.token);
                value.operand = storage;
            }
            auto result = loadAggregate(value);
            output_ << "    ret " << llvmType(*value.arrayType) << " " << result << "\n";
            terminated_ = true;
            return;
        }
        if (scope.target.empty()) {
            if (value.type == ValueType::Void || value.type == ValueType::Object) {
                output_ << "    ret void\n";
            }
            else {
                output_ << "    ret " << valueLLVM(value) << " " << value.operand << "\n";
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
    else if (node.type == NodeType::StaticIf) {
        emitStaticIf(node);
    }
    else if (node.type == NodeType::ExpressionStatement) {
        emitExpression(*node.children[0]);
    }
    else {
        throw error(node.token, "Invalid statement");
    }
}

Assembler::Value Assembler::emitIf(const ASTNode& node, bool expression, std::optional<ValueType> expected) {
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
        values_.back().ownerDepth = owners_.size();
        values_.back().temporaryDepth = temporaries_.size();
    }
    bool wasUnreachable = unreachableEvaluation_;
    auto fieldsBefore = initializedFields_;
    auto pointersBefore = pointerFacts_;
    auto memoryBefore = nonnullMemory_;
    refinePointers(*node.children[0], true);
    unreachableEvaluation_ = wasUnreachable || (condition.constant && *condition.constant == 0);
    startBlock(yes);
    emitBlock(*node.children[1]);
    bool yesFalls = !terminated_;
    auto fieldsYes = initializedFields_;
    auto pointersYes = pointerFacts_;
    auto memoryYes = nonnullMemory_;
    if (yesFalls) {
        if (expression) {
            throw error(node.token, "If expression has a path without a value");
        }
        branch(merge);
    }
    startBlock(no);
    initializedFields_ = fieldsBefore;
    pointerFacts_ = pointersBefore;
    nonnullMemory_ = memoryBefore;
    refinePointers(*node.children[0], false);
    unreachableEvaluation_ = wasUnreachable || (condition.constant && *condition.constant != 0);
    if (node.children.size() == 3) {
        emitBlock(*node.children[2]);
    }
    bool noFalls = !terminated_;
    if (yesFalls && noFalls) {
        pointerFacts_ = mergePointerFacts(pointersYes, pointerFacts_);
        for (auto it = nonnullMemory_.begin(); it != nonnullMemory_.end();) {
            if (!memoryYes.contains(*it)) { it = nonnullMemory_.erase(it); }
            else { ++it; }
        }
    }
    else if (yesFalls) {
        pointerFacts_ = std::move(pointersYes);
        nonnullMemory_ = std::move(memoryYes);
    }
    if (yesFalls && noFalls) {
        for (auto it = initializedFields_.begin(); it != initializedFields_.end();) {
            if (!fieldsYes.contains(*it)) { it = initializedFields_.erase(it); }
            else { ++it; }
        }
    }
    else if (yesFalls) { initializedFields_ = std::move(fieldsYes); }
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
        if (scope.type == ValueType::Object || scope.type == ValueType::Pointer) { output_ << "ptr "; }
        else if (scope.typeInfo) { output_ << llvmType(*scope.typeInfo) << " "; }
        else { output_ << scalarType(*scope.type) << " "; }
        for (std::size_t i = 0; i < scope.incoming.size(); ++i) {
            if (i != 0) {
                output_ << ", ";
            }
            output_ << "[ " << scope.incoming[i].first << ", %" << scope.incoming[i].second << " ]";
        }
        output_ << "\n";
        Value value{*scope.type, result};
        value.arrayType = scope.typeInfo;
        value.origin = scope.origin;
        value.nonnull = scope.nonnull;
        value.lifetime = scope.lifetime;
        return value;
    }
    if (yesFalls || noFalls) {
        startBlock(merge);
    }
    else {
        terminated_ = true;
    }
    return {ValueType::Int, "0"};
}

void Assembler::emitStaticIf(const ASTNode& node) {
    bool previousFolding = foldingConstants_;
    bool previousWide = wideConstants_;
    foldingConstants_ = true;
    wideConstants_ = true;
    Value condition = emitExpression(*node.children[0]);
    foldingConstants_ = previousFolding;
    wideConstants_ = previousWide;
    if (condition.type != ValueType::Bool || !condition.constant) {
        throw error(node.token, "Static if condition must be a compile-time bool");
    }
    const bool taken = *condition.constant != 0;
    if (taken) {
        emitBlock(*node.children[1]);
        return;
    }
    if (node.children.size() < 3) {
        return;
    }
    const ASTNode& otherwise = *node.children[2];
    if (otherwise.type == NodeType::StaticIf) {
        emitStaticIf(otherwise);
        return;
    }
    emitBlock(otherwise);
}

void Assembler::requireStandard(const Token& token, const std::string& feature) const {
    if (standardDisabled_) {
        throw error(token, "'" + feature + "' is not available under #pragma NO_STD");
    }
}

std::string Assembler::diagnosticMessage(const ASTNode& call) const {
    if (call.children.size() != 1) {
        throw error(call.token, call.token.text + " expects one argument");
    }
    const ASTNode& argument = *call.children[0];
    if (argument.type != NodeType::StringLiteral && argument.type != NodeType::CStringLiteral) {
        throw error(call.token, call.token.text + " requires a string literal");
    }
    TokenType type = String;
    if (argument.type == NodeType::CStringLiteral) {
        type = CString;
    }
    try {
        std::string message = decodeString(argument.token.text, type);
        if (argument.type == NodeType::CStringLiteral && !message.empty()) {
            message.pop_back();
        }
        return message;
    }
    catch (const std::runtime_error& exception) {
        throw error(argument.token, exception.what());
    }
}

std::string Assembler::floatingOperand(double value, ValueType type) {
    if (type == ValueType::Float) {
        value = static_cast<double>(static_cast<float>(value));
    }
    std::ostringstream text;
    text << "0x" << std::uppercase << std::hex << std::setfill('0') << std::setw(16)
         << std::bit_cast<std::uint64_t>(value);
    return text.str();
}

Assembler::Value Assembler::numericLiteral(const Token& token, std::optional<ValueType> expected, bool negative) {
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
    BigInteger value;
    if (token.text.starts_with("0x") || token.text.starts_with("0X")) {
        for (std::size_t i = 2; i < token.text.size(); ++i) {
            char c = token.text[i];
            int digit = c - '0';
            if (c >= 'a' && c <= 'f') { digit = c - 'a' + 10; }
            else if (c >= 'A' && c <= 'F') { digit = c - 'A' + 10; }
            value = value * 16 + digit;
        }
    }
    else {
        value = BigInteger(token.text);
    }
    if (negative) {
        value = -value;
    }
    if (!wideConstants_ && !TypeHandler::fits(type, value)) {
        throw error(token, "Integer literal out of range: " + value.str() + " for " + std::string(TypeHandler::get(type).name));
    }
    return {type, value.str(), value};
}

std::optional<Assembler::ValueType> Assembler::numericHint(const ASTNode& node) const {
    if (node.type == NodeType::Identifier) {
        auto binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::Variable) {
            auto type = binding.variable->value.type;
            if (TypeHandler::integer(type) || TypeHandler::floating(type) || type == ValueType::UniChar) {
                return type;
            }
            const auto& info = binding.variable->value.arrayType;
            if (type == ValueType::Array && info && info->isList && info->element && !info->element->element &&
                info->element->scalar == ValueType::Int8) { return ValueType::Array; }
        }
    }
    if (node.type == NodeType::FunctionCall) {
        Binding binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::Function && binding.function.function) {
            Type type = binding.function.function->declaredType;
            if (!type->parameterName.empty() && !node.typeArguments.empty()) { type = node.typeArguments.front(); }
            ValueType value = valueType(*type);
            if (TypeHandler::integer(value) || TypeHandler::floating(value) || value == ValueType::UniChar || value == ValueType::Array) {
                return value;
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

Assembler::Value Assembler::emitExpression(const ASTNode& node, std::optional<ValueType> expected) {
    if (node.type == NodeType::NullLiteral) {
        Value value{ValueType::Null, "null"};
        if (expected == ValueType::Pointer) { value.type = ValueType::Pointer; }
        value.origin = Origin::External;
        return value;
    }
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
        bool listCharacter = !expected || *expected == ValueType::Array;
        if (listCharacter) {
            requireStandard(node.token, "string");
            std::string bytes;
            try { bytes = encodeUtf8Codepoint(code); }
            catch (const std::runtime_error& exception) { throw error(node.token, exception.what()); }
            auto element = std::make_shared<TypeInfo>();
            element->scalar = ValueType::Int8;
            auto type = std::make_shared<TypeInfo>();
            type->element = element;
            type->isList = true;
            std::string storage = registerName();
            std::string handle = registerName();
            allocations_ << "    " << storage << " = alloca ptr\n";
            output_ << "    " << handle << " = call ptr @c4r_list_create(i64 1, ptr null, ptr null)\n";
            output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
            for (unsigned char byte : bytes) {
                std::string address = registerName();
                allocations_ << "    " << address << " = alloca i8\n";
                output_ << "    store i8 " << static_cast<unsigned int>(byte) << ", ptr " << address << "\n";
                output_ << "    call void @c4r_list_push(ptr " << handle << ", ptr " << address << ")\n";
            }
            Value value{ValueType::Array, storage, std::nullopt, type, false};
            value.temporary = true;
            temporaries_.push_back(value);
            return value;
        }
        ValueType type = *expected;
        BigInteger value(static_cast<long long>(code));
        if (type != ValueType::UniChar && (!TypeHandler::integer(type) || !TypeHandler::fits(type, value))) {
            throw error(node.token, "Character literal out of range for expected type");
        }
        return {type, value.str(), value};
    }
    if (node.type == NodeType::StringLiteral) {
        requireStandard(node.token, "string");
        std::string bytes;
        try { bytes = decodeString(node.token.text, String); }
        catch (const std::runtime_error& exception) { throw error(node.token, exception.what()); }
        std::vector<std::uint32_t> codepoints;
        try { codepoints = decodeUtf8Codepoints(bytes); }
        catch (const std::runtime_error& exception) { throw error(node.token, exception.what()); }
        auto element = std::make_shared<TypeInfo>();
        element->element = std::make_shared<TypeInfo>();
        element->element->scalar = ValueType::Int8;
        element->isList = true;
        auto type = std::make_shared<TypeInfo>();
        type->element = element;
        type->isList = true;
        std::string storage = registerName();
        std::string handle = registerName();
        allocations_ << "    " << storage << " = alloca ptr\n";
        output_ << "    " << handle << " = call ptr @c4r_list_create(i64 8, ptr @c4r_list_copy_handle, ptr @c4r_list_drop_handle)\n";
        output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
        for (std::uint32_t codepoint : codepoints) {
            std::string bytes = encodeUtf8Codepoint(codepoint);
            std::string character = registerName();
            allocations_ << "    " << character << " = alloca ptr\n";
            std::string characterHandle = registerName();
            output_ << "    " << characterHandle << " = call ptr @c4r_list_create(i64 1, ptr null, ptr null)\n";
            for (unsigned char byte : bytes) {
                std::string address = registerName();
                allocations_ << "    " << address << " = alloca i8\n";
                output_ << "    store i8 " << static_cast<unsigned int>(byte) << ", ptr " << address << "\n";
                output_ << "    call void @c4r_list_push(ptr " << characterHandle << ", ptr " << address << ")\n";
            }
            output_ << "    store ptr " << characterHandle << ", ptr " << character << "\n";
            output_ << "    call void @c4r_list_push(ptr " << handle << ", ptr " << character << ")\n";
            output_ << "    call void @c4r_list_release(ptr " << characterHandle << ")\n";
        }
        Value value{ValueType::Array, storage, std::nullopt, type, false};
        value.temporary = true;
        temporaries_.push_back(value);
        return value;
    }
    if (node.type == NodeType::CStringLiteral) {
        std::string bytes;
        try { bytes = decodeString(node.token.text, CString); }
        catch (const std::runtime_error& exception) { throw error(node.token, exception.what()); }
        std::string pointer = addStringLiteral(bytes);
        auto pointee = std::make_shared<TypeInfo>();
        pointee->scalar = ValueType::Int8;
        auto type = std::make_shared<TypeInfo>();
        type->pointee = pointee;
        Value value{ValueType::Pointer, pointer, std::nullopt, type};
        value.nonnull = true;
        value.origin = Origin::External;
        return value;
    }
    if (node.type == NodeType::FormatStringLiteral) {
        requireStandard(node.token, "string");
        auto element = std::make_shared<TypeInfo>();
        element->element = std::make_shared<TypeInfo>();
        element->element->scalar = ValueType::Int8;
        element->isList = true;
        auto type = std::make_shared<TypeInfo>();
        type->element = element;
        type->isList = true;
        std::string storage = registerName();
        std::string handle = registerName();
        allocations_ << "    " << storage << " = alloca ptr\n";
        output_ << "    " << handle << " = call ptr @c4r_list_create(i64 8, ptr @c4r_list_copy_handle, ptr @c4r_list_drop_handle)\n";
        output_ << "    store ptr " << handle << ", ptr " << storage << "\n";
        for (const auto& part : node.children) {
            if (part->type == NodeType::StringSegment) {
                std::string bytes;
                try { bytes = decodeString("\"" + part->token.text + "\"", String); }
                catch (const std::runtime_error& exception) { throw error(part->token, exception.what()); }
                std::vector<std::uint32_t> codepoints;
                try { codepoints = decodeUtf8Codepoints(bytes); }
                catch (const std::runtime_error& exception) { throw error(part->token, exception.what()); }
                for (std::uint32_t codepoint : codepoints) {
                    output_ << "    call void @c4r_list_append_codepoint(ptr " << handle << ", i32 " << codepoint << ")\n";
                }
                continue;
            }
            Value embedded = emitExpression(*part);
            if (embedded.type == ValueType::Array && embedded.arrayType && embedded.arrayType->isList &&
                embedded.arrayType->element->isList && embedded.arrayType->element->element &&
                embedded.arrayType->element->element->scalar == ValueType::Int8) {
                std::string embeddedHandle = registerName();
                output_ << "    " << embeddedHandle << " = load ptr, ptr " << embedded.operand << "\n";
                output_ << "    call void @c4r_list_append_list(ptr " << handle << ", ptr " << embeddedHandle << ")\n";
            }
            else if (embedded.type == ValueType::Array && embedded.arrayType && embedded.arrayType->isList &&
                !embedded.arrayType->element->element && embedded.arrayType->element->scalar == ValueType::Int8) {
                std::string embeddedHandle = registerName();
                std::string address = registerName();
                output_ << "    " << embeddedHandle << " = load ptr, ptr " << embedded.operand << "\n";
                allocations_ << "    " << address << " = alloca ptr\n";
                output_ << "    store ptr " << embeddedHandle << ", ptr " << address << "\n";
                output_ << "    call void @c4r_list_push(ptr " << handle << ", ptr " << address << ")\n";
            }
            else if (embedded.type == ValueType::Bool) {
                std::string boolean = registerName();
                output_ << "    " << boolean << " = zext i1 " << embedded.operand << " to i32\n";
                output_ << "    call void @c4r_list_append_bool(ptr " << handle << ", i32 " << boolean << ")\n";
            }
            else if (embedded.type == ValueType::Float || embedded.type == ValueType::Double) {
                std::string number = embedded.operand;
                if (embedded.type == ValueType::Float) {
                    number = registerName();
                    output_ << "    " << number << " = fpext float " << embedded.operand << " to double\n";
                }
                output_ << "    call void @c4r_list_append_f64(ptr " << handle << ", double " << number << ")\n";
            }
            else if (embedded.type == ValueType::UniChar || embedded.type == ValueType::Int8) {
                std::string codepoint = embedded.operand;
                const auto& scalar = TypeHandler::get(embedded.type);
                if (scalar.bits < 32) {
                    codepoint = registerName();
                    output_ << "    " << codepoint << " = " << (scalar.isSigned ? "sext" : "zext") << " "
                            << scalar.llvm << " " << embedded.operand << " to i32\n";
                }
                output_ << "    call void @c4r_list_append_codepoint(ptr " << handle << ", i32 " << codepoint << ")\n";
            }
            else if (TypeHandler::integer(embedded.type)) {
                const auto& scalar = TypeHandler::get(embedded.type);
                std::string number = embedded.operand;
                if (scalar.bits < 64) {
                    number = registerName();
                    output_ << "    " << number << " = " << (scalar.isSigned ? "sext" : "zext") << " "
                            << scalar.llvm << " " << embedded.operand << " to i64\n";
                }
                output_ << "    call void @c4r_list_append_" << (scalar.isSigned ? "i64" : "u64")
                        << "(ptr " << handle << ", i64 " << number << ")\n";
            }
            else { throw error(part->token, "Unsupported format expression type"); }
        }
        Value value{ValueType::Array, storage, std::nullopt, type, false};
        value.temporary = true;
        temporaries_.push_back(value);
        return value;
    }
    if (node.type == NodeType::Identifier) {
        Binding binding = resolveName(node.token.text, node.qualifiers);
        if (binding.kind == BindingKind::Field && currentObject_) {
            Value self{ValueType::Object, selfAddress_};
            self.arrayType = userTypes_.at(currentObject_).type;
            self.writable = true;
            self.origin = Origin::Parameter;
            Value value = readField(fieldAddress(self, node.token));
            applyMemoryFact(node, value);
            return value;
        }
        if (binding.kind == BindingKind::EnumMember) {
            if (binding.symbol->owner->declaration->functionEnum) {
                FunctionSymbol function = enumFunction(*binding.symbol, node.token);
                std::vector<std::unique_ptr<ASTNode>> arguments;
                return emitFunctionCall(*function.function, "@" + function.symbol, node.token, arguments, true);
            }
            return enumValue(*binding.symbol, node.token);
        }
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
        if (binding.kind == BindingKind::Function || binding.kind == BindingKind::Method) {
            return emitCall(node);
        }
        throw error(node.token, "Undeclared identifier '" + node.token.text + "'");
    }
    if (node.type == NodeType::FunctionCall) {
        if (node.token.text == "input" && node.qualifiers.empty()) { return emitInput(node, expected); }
        return emitCall(node);
    }
    if (node.type == NodeType::MethodCall) { return emitMethodCall(node); }
    if (node.type == NodeType::MemberAccess) {
        Value value = readField(fieldAddress(emitExpression(*node.children[0]), node.token));
        applyMemoryFact(node, value);
        return value;
    }
    if (node.type == NodeType::Index) {
        ElementAddress element = emitIndexAddress(node);
        if (valueType(*element.type) == ValueType::Object) {
            Value value{ValueType::Object, element.address, std::nullopt, element.type, element.writable};
            value.origin = element.origin;
            value.lifetime = element.lifetime;
            return value;
        }
        if (element.type->element) {
            Value value{ValueType::Array, element.address, std::nullopt, element.type, element.writable};
            value.origin = element.origin;
            value.lifetime = element.lifetime;
            return value;
        }
        std::string result = registerName();
        output_ << "    " << result << " = load " << llvmType(*element.type) << ", ptr " << element.address << "\n";
        Value value{valueType(*element.type), result};
        if (element.type->declaration || element.type->pointee) { value.arrayType = element.type; }
        applyMemoryFact(node, value);
        return value;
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
        if (node.token.text == "&") {
            auto address = emitAddress(child);
            if (address.origin == Origin::Local && !address.lifetime) {
                throw error(node.token, "Cannot take the address of a temporary");
            }
            if (analysisPass_ && address.writable && selfDerived_.contains(address.address) &&
                methodOwners_.contains(currentFunction_)) {
                mutatingMethods_.insert(currentFunction_);
            }
            auto type = std::make_shared<TypeInfo>();
            type->pointee = address.type;
            type->pointeeMutable = address.writable;
            Value value{ValueType::Pointer, address.address, std::nullopt, type};
            value.nonnull = true;
            value.origin = address.origin;
            value.pointsTo = address.declaration;
            value.lifetime = address.lifetime;
            return value;
        }
        if (node.token.text == "ack") {
            bool previous = acknowledged_;
            acknowledged_ = true;
            Value value = emitExpression(child, expected);
            acknowledged_ = previous;
            if (value.type == ValueType::Pointer) { value.uncheckedAllowed = true; }
            return value;
        }
        if (node.token.text == "*") {
            Value pointer = dereference(node);
            Type type = pointer.arrayType->pointee;
            Value value{valueType(*type), pointer.operand, std::nullopt, type, pointer.arrayType->pointeeMutable};
            value.origin = pointer.origin;
            value.lifetime = pointer.lifetime;
            value.pointsTo = pointer.pointsTo;
            if (value.type == ValueType::Object || value.type == ValueType::Array) { return value; }
            std::string result = registerName();
            output_ << "    " << result << " = load " << llvmType(*type) << ", ptr " << pointer.operand << "\n";
            value.operand = result;
            if (value.type == ValueType::Pointer) {
                value.origin = Origin::Unknown;
                auto fact = pointerFacts_.find(pointer.pointsTo);
                if (fact != pointerFacts_.end()) {
                    value.nonnull = fact->second.nonnull;
                    value.origin = fact->second.origin;
                    value.pointsTo = fact->second.pointsTo;
                    value.lifetime = fact->second.lifetime;
                }
                applyMemoryFact(node, value);
            }
            return value;
        }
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
        auto facts = pointerFacts_;
        auto memory = nonnullMemory_;
        refinePointers(*node.children[0], true);
        bool previous = unreachableEvaluation_;
        unreachableEvaluation_ = previous || left.constant == 0;
        Value right = emitExpression(*node.children[1]);
        pointerFacts_ = mergePointerFacts(facts, pointerFacts_);
        for (auto it = nonnullMemory_.begin(); it != nonnullMemory_.end();) {
            if (!memory.contains(*it)) { it = nonnullMemory_.erase(it); }
            else { ++it; }
        }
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

Assembler::Value Assembler::checkedArithmetic(const Token& token, const std::string& operation, const Value& left, const Value& right) {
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

bool Assembler::canWiden(ValueType from, ValueType to) const {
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

Assembler::Value Assembler::widen(Value value, ValueType target, const Token& token) {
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

Assembler::Value Assembler::emitBinary(const Token& token, Value left, Value right) {
    const std::string& op = token.text;
    if (left.type == ValueType::Pointer || right.type == ValueType::Pointer ||
        left.type == ValueType::Null || right.type == ValueType::Null) {
        if (op != "==" && op != "!=") { throw error(token, "Pointers support only equality comparisons"); }
        if ((left.type != ValueType::Pointer && left.type != ValueType::Null) ||
            (right.type != ValueType::Pointer && right.type != ValueType::Null)) {
            throw error(token, "Pointer comparison type mismatch");
        }
        if (left.arrayType && right.arrayType &&
            !TypeHandler::equal(*left.arrayType->pointee, *right.arrayType->pointee)) {
            throw error(token, "Pointer comparison type mismatch");
        }
        std::string result = registerName();
        std::string predicate = "eq";
        if (op == "!=") { predicate = "ne"; }
        output_ << "    " << result << " = icmp " << predicate << " ptr " << left.operand << ", " << right.operand << "\n";
        return {ValueType::Bool, result};
    }
    if (left.type == ValueType::Enum || right.type == ValueType::Enum) {
        if (left.type != right.type || !left.arrayType || !right.arrayType ||
            !TypeHandler::equal(*left.arrayType, *right.arrayType) || (op != "==" && op != "!=")) {
            throw error(token, "Enum operand type mismatch");
        }
        ValueType base = valueType(*left.arrayType->declaration->declaredType);
        left.type = base;
        right.type = base;
        left.arrayType.reset();
        right.arrayType.reset();
        return emitBinary(token, std::move(left), std::move(right));
    }
    if (left.type == ValueType::Array && right.type == ValueType::Array && left.arrayType && right.arrayType &&
        left.arrayType->isList && right.arrayType->isList && left.arrayType->element && right.arrayType->element &&
        !left.arrayType->element->element && !right.arrayType->element->element &&
        left.arrayType->element->scalar == ValueType::Int8 && right.arrayType->element->scalar == ValueType::Int8 &&
        (op == "==" || op == "!=")) {
        std::string leftHandle = registerName();
        std::string rightHandle = registerName();
        std::string equal = registerName();
        output_ << "    " << leftHandle << " = load ptr, ptr " << left.operand << "\n";
        output_ << "    " << rightHandle << " = load ptr, ptr " << right.operand << "\n";
        output_ << "    " << equal << " = call i1 @c4r_list_equal_bytes(ptr " << leftHandle << ", ptr " << rightHandle << ")\n";
        if (op == "==") { return {ValueType::Bool, equal}; }
        std::string result = registerName();
        output_ << "    " << result << " = xor i1 " << equal << ", true\n";
        return {ValueType::Bool, result};
    }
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
    if (op == "&") {
        if (!integer) { throw error(token, "Bitwise AND requires integers"); }
        std::optional<BigInteger> constant;
        if (left.constant && right.constant) {
            constant = bitwiseAnd(*left.constant, *right.constant, TypeHandler::get(left.type));
        }
        if (foldingConstants_) {
            if (!constant) { throw error(token, "Expected constant expression"); }
            return {left.type, constant->str(), constant};
        }
        std::string result = registerName();
        output_ << "    " << result << " = and " << scalarType(left.type) << " " << left.operand << ", " << right.operand << "\n";
        return {left.type, result, constant};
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

} // namespace c4r
