#pragma once

#include "AST.hpp"
#include "SymbolTable.hpp"
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace c4r {

class Assembler {
public:
    std::string assemble(const ASTNode& program);

private:
    std::string assemblePass(const ASTNode& program);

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
    SymbolTable symbols_;
    NamespaceScope* currentNamespace_ = nullptr;
    std::unordered_map<const ASTNode*, NamespaceScope*> declarationScopes_;
    std::unordered_map<const ASTNode*, std::string> irNames_;
    std::vector<const ASTNode*> globalDeclarations_;
    std::vector<const ASTNode*> functionDeclarations_;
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
    void registerDeclarations(const ASTNode& node, NamespaceScope& scope, bool explicitMain);
    struct Instance {
        std::unique_ptr<ASTNode> body;
        std::string symbol;
    };
    // Both capture analysis and emission use declaration addresses as identities.
    std::unordered_map<const ASTNode*, std::unordered_map<std::string, Instance>> instances_;
    std::unordered_set<const ASTNode*> scheduled_;
    std::unordered_map<const ASTNode*, std::vector<LexicalScope>> genericScopes_;

    static void validateType(Type type, const std::unordered_set<std::string>& names, const Token& token);
    static void validateTypes(const ASTNode& node, std::unordered_set<std::string> names);
    static Type substitute(const Type& type, const Substitutions& bindings);
    static std::unique_ptr<ASTNode> specialize(const ASTNode& node, const Substitutions& bindings);
    void inferType(const TypeInfo& formal, const Type& actual, Substitutions& bindings, const Token& token) const;
    FunctionSymbol instantiate(const ASTNode& definition, const std::vector<Type>& types,
                               const std::vector<Value>& arguments, const Token& token);

    void propagateCaptures();

    bool requiresAddress(const ASTNode* declaration) const;

    std::string emitFunction(const ASTNode& function, bool entryPoint, const std::string& localSymbol = "");

    void validateGlobalConstant(const ASTNode& node) const;

    std::string globalInitializer(const ASTNode& node, const TypeInfo& type, Value* scalar = nullptr);

    std::string emitGlobal(const ASTNode& node);

    static std::runtime_error error(const Token& token, const std::string& message);
    std::string registerName();
    std::string blockName();
    void startBlock(const std::string& name);
    void branch(const std::string& destination);
    enum class BindingKind { Missing, Variable, OuterVariable, Function };
    struct Binding {
        BindingKind kind = BindingKind::Missing;
        const Variable* variable = nullptr;
        FunctionSymbol function{nullptr, ""};
    };
    Binding resolveName(const std::string& name, const std::vector<Token>& qualifiers = {}) const;
    [[noreturn]] void captureError(const Token& token) const;
    Variable findVariable(const ASTNode& node) const;
    std::string captureAddress(const ASTNode* declaration, const Token& token) const;
    Value emitCall(const ASTNode& call);
    Value emitFunctionCall(const ASTNode& definition, std::string callee, const Token& token,
                           const std::vector<std::unique_ptr<ASTNode>>& arguments, bool direct,
                           const std::vector<std::shared_ptr<TypeInfo>>& types = {});
    Value readVariable(const Variable& variable);
    std::string loadAggregate(const Value& array);
    static ValueType valueType(const TypeInfo& type);
    static std::string scalarType(ValueType type);
    std::string llvmType(const TypeInfo& type) const;
    struct ElementAddress {
        std::shared_ptr<TypeInfo> type;
        std::string address;
        bool writable;
    };
    ElementAddress emitIndexAddress(const ASTNode& node);
    void initializeArray(const ASTNode& initializer, const TypeInfo& type, const std::string& address);
    std::vector<LexicalScope> snapshotScopes() const;
    FunctionSymbol scheduleFunctionExpression(const ASTNode& node);
    bool sameSignature(const ASTNode& left, const ASTNode& right) const;
    Value emitFunctionValue(const ASTNode& node);
    void emitStatements(const ASTNode& node);
    void emitBlock(const ASTNode& node);
    void emitStatement(const ASTNode& node);
    Value emitIf(const ASTNode& node, bool expression, std::optional<ValueType> expected = std::nullopt);
    static std::string floatingOperand(double value, ValueType type);
    Value numericLiteral(const Token& token, std::optional<ValueType> expected, bool negative = false);
    std::optional<ValueType> numericHint(const ASTNode& node) const;
    Value emitExpression(const ASTNode& node, std::optional<ValueType> expected = std::nullopt);
    Value checkedArithmetic(const Token& token, const std::string& operation, const Value& left, const Value& right);

    bool canWiden(ValueType from, ValueType to) const;
    Value widen(Value value, ValueType target, const Token& token);
    Value emitBinary(const Token& token, Value left, Value right);
};

} // namespace c4r
