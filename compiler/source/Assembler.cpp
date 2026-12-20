#include "Assembler.hpp"
#include "Lexer.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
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

std::string Assembler::assemble(const ASTNode& program) {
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

std::string Assembler::assemblePass(const ASTNode& program) {
    if (program.type != NodeType::Program) {
        throw std::invalid_argument("Expected program node");
    }
    needsTrap_ = false;
    intrinsics_.clear();
    declarationScopes_.clear();
    irNames_.clear();
    globalDeclarations_.clear();
    functionDeclarations_.clear();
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
    for (const auto& node : program.children) {
        if (node->type == NodeType::FunctionDefinition && node->token.text == "main") {
            mainFunction = node.get();
        }
    }
    registerDeclarations(program, symbols_.root(), mainFunction != nullptr);
    std::string ir;
    for (const ASTNode* node : globalDeclarations_) {
        currentNamespace_ = declarationScopes_.at(node);
        ir += emitGlobal(*node);
    }
    if (mainFunction) {
        if (!mainFunction->typeParameters.empty() || valueType(*mainFunction->declaredType) != ValueType::Int || mainFunction->children.size() != 1) {
            throw error(mainFunction->token, "Invalid main signature");
        }
        for (const auto& node : program.children) {
            if (node->type != NodeType::VariableDeclaration && node->type != NodeType::FunctionDefinition && node->type != NodeType::NamespaceDefinition) {
                throw error(node->token, "Top-level statements are not allowed with explicit main");
            }
        }
    }
    for (const ASTNode* node : functionDeclarations_) {
        if (node->typeParameters.empty()) {
            ir += emitFunction(*node, node == mainFunction);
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

void Assembler::registerDeclarations(const ASTNode& node, NamespaceScope& scope, bool explicitMain) {
    for (const auto& child : node.children) {
        if (child->type == NodeType::NamespaceDefinition) {
            NamespaceScope* nested = symbols_.declareNamespace(scope, child->token);
            if (!nested) {
                throw error(child->token, "Duplicate namespace or symbol");
            }
            registerDeclarations(*child, *nested, explicitMain);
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
        if (variable && !scope.parent && !explicitMain) {
            continue;
        }
        const Symbol* symbol = symbols_.declare(scope, child->token, function ? SymbolKind::Function : SymbolKind::Variable, *child);
        if (!symbol) {
            throw error(child->token, "Duplicate declaration '" + child->token.text + "'");
        }
        declarationScopes_[child.get()] = &scope;
        irNames_[child.get()] = symbol->irName;
        if (function) {
            functionDeclarations_.push_back(child.get());
            for (std::size_t i = 0; i + 1 < child->children.size(); ++i) {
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

void Assembler::validateType(Type type, const std::unordered_set<std::string>& names, const Token& token) {
    while (type && type->element) {
        type = type->element;
    }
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
    for (const auto& child : node.children) {
        validateTypes(*child, names);
    }
}

Assembler::Type Assembler::substitute(const Type& type, const Substitutions& bindings) {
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

std::unique_ptr<ASTNode> Assembler::specialize(const ASTNode& node, const Substitutions& bindings) {
    auto copy = std::make_unique<ASTNode>();
    copy->type = node.type;
    copy->token = node.token;
    copy->operators = node.operators;
    copy->mutableVariable = node.mutableVariable;
    copy->constantVariable = node.constantVariable;
    copy->qualifiers = node.qualifiers;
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
    if (formal.element && actual->element && formal.length == actual->length) {
        inferType(*formal.element, actual->element, bindings, token);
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
    declarationScopes_[instance.body.get()] = declarationScopes_.at(&definition);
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
            if (node->type != NodeType::FunctionDefinition && node->type != NodeType::NamespaceDefinition &&
                (!terminated_ || node->type == NodeType::CaptureDeclaration)) {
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

std::string Assembler::globalInitializer(const ASTNode& node, const TypeInfo& type, Value* scalar) {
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
    const std::string& symbol = irNames_.at(&node);
    std::string name = "@" + symbol;
    if (node.declaredType->isFunction) {
        if (node.children[0]->type == NodeType::Identifier &&
            resolveName(node.children[0]->token.text, node.children[0]->qualifiers).kind == BindingKind::Variable) {
            throw error(node.children[0]->token, "Global initializer cannot reference a variable");
        }
        Value value = emitFunctionValue(*node.children[0]);
        std::string initializer = value.operand;
        value.operand = name;
        globals_.emplace(symbol, Variable{std::move(value), node.mutableVariable, true});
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
    globals_.emplace(symbol, Variable{std::move(value), node.mutableVariable, true, nullptr, nullptr, node.constantVariable});
    std::string kind = "constant ";
    if (node.mutableVariable) {
        kind = "global ";
    }
    return name + " = " + kind + llvmType(*type) + " " + initializer + "\n";
}

std::runtime_error Assembler::error(const Token& token, const std::string& message) {
    return std::runtime_error(message + " at " + std::to_string(token.line) + ":" + std::to_string(token.column));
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
    if (qualifiers.empty()) {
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
    Binding binding = resolveName(token.text, call.qualifiers);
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
                       const std::vector<std::shared_ptr<TypeInfo>>& types) {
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

Assembler::Value Assembler::readVariable(const Variable& variable) {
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

std::string Assembler::loadAggregate(const Value& array) {
    auto result = registerName();
    output_ << "    " << result << " = load " << llvmType(*array.arrayType) << ", ptr " << array.operand << "\n";
    return result;
}

Assembler::ValueType Assembler::valueType(const TypeInfo& type) {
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
    if (!type.element) {
        return scalarType(valueType(type));
    }
    return "[" + std::to_string(type.length) + " x " + llvmType(*type.element) + "]";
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

void Assembler::initializeArray(const ASTNode& initializer, const TypeInfo& type, const std::string& address) {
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
            emitStatement(*child);
        }
    }
}

void Assembler::emitBlock(const ASTNode& node) {
    scopes_.emplace_back();
    localFunctions_.emplace_back();
    emitStatements(node);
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
        Variable variable = findVariable(*node.children[0]);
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
    BigInteger value(token.text);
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
        Binding binding = resolveName(node.token.text, node.qualifiers);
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

} // namespace c4r
