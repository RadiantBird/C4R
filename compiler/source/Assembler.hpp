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
    std::string assemble(const ASTNode& entry, const std::vector<const ASTNode*>& modules);

private:
    std::string assemblePass(const ASTNode& entry, const std::vector<const ASTNode*>& modules);
    std::string runtimeDeclarations(std::unordered_set<std::string>& declared) const;

    using ValueType = ScalarKind;
    enum class Origin { Unknown, Local, Parameter, External };
    struct Value {
        ValueType type;
        std::string operand;
        std::optional<BigInteger> constant = std::nullopt;
        std::shared_ptr<TypeInfo> arrayType;
        bool writable = false;
        const ASTNode* signature = nullptr;
        std::optional<double> floatingConstant = std::nullopt;
        bool temporary = false;
        bool nonnull = false;
        Origin origin = Origin::Unknown;
        const ASTNode* pointsTo = nullptr;
        bool uncheckedAllowed = false;
        const ASTNode* lifetime = nullptr;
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
        std::shared_ptr<TypeInfo> typeInfo;
        std::size_t ownerDepth = 0;
        std::size_t temporaryDepth = 0;
        Origin origin = Origin::Unknown;
        bool nonnull = false;
        const ASTNode* lifetime = nullptr;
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
    std::ostringstream literalGlobals_;
    std::vector<std::unordered_map<std::string, Variable>> scopes_;
    std::vector<ValueScope> values_;
    SymbolTable symbols_;
    NamespaceScope* currentNamespace_ = nullptr;
    std::unordered_map<const ASTNode*, NamespaceScope*> declarationScopes_;
    std::unordered_map<const ASTNode*, std::string> irNames_;
    std::vector<const ASTNode*> globalDeclarations_;
    std::vector<const ASTNode*> globalObjectInitializers_;
    std::vector<const ASTNode*> functionDeclarations_;
    struct UserType {
        std::shared_ptr<TypeInfo> type;
        NamespaceScope* scope;
        std::vector<const ASTNode*> fields;
        std::unordered_map<std::string, const ASTNode*> methods;
        std::vector<const ASTNode*> constructors;
        const ASTNode* destructor = nullptr;
    };
    std::unordered_map<const ASTNode*, UserType> userTypes_;
    std::unordered_map<const ASTNode*, BigInteger> enumValues_;
    std::unordered_map<const ASTNode*, FunctionSymbol> enumFunctions_;
    std::unordered_map<const ASTNode*, const ASTNode*> methodOwners_;
    std::unordered_map<const ASTNode*, std::string> methodSymbols_;
    std::unordered_set<const ASTNode*> mutatingMethods_;
    std::vector<std::pair<const ASTNode*, const ASTNode*>> methodCalls_;
    std::vector<std::vector<Variable>> owners_;
    std::vector<Value> temporaries_;
    std::string constructionTarget_;
    std::string replacementTarget_;
    std::unordered_set<const ASTNode*> initializedFields_;
    std::vector<const ASTNode*> typeDeclarations_;
    const ASTNode* currentObject_ = nullptr;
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
    std::size_t nextStringLiteral_ = 0;
    std::string currentBlock_;
    bool terminated_ = false;
    bool needsTrap_ = false;
    bool unreachableEvaluation_ = false;
    bool foldingConstants_ = false;
    bool standardDisabled_ = false;
    bool wideConstants_ = false;
    std::unordered_set<std::string> intrinsics_;
    struct PointerFact {
        bool nonnull = false;
        Origin origin = Origin::Unknown;
        const ASTNode* pointsTo = nullptr;
        const ASTNode* lifetime = nullptr;
    };
    std::unordered_map<const ASTNode*, PointerFact> pointerFacts_;
    std::unordered_set<std::string> nonnullMemory_;
    using PointerFacts = std::unordered_map<const ASTNode*, PointerFact>;
    static PointerFacts mergePointerFacts(const PointerFacts& left, const PointerFacts& right);
    std::unordered_map<std::string, Origin> addressOrigins_;
    std::unordered_set<const ASTNode*> addressTaken_;
    bool acknowledged_ = false;

    using Type = std::shared_ptr<TypeInfo>;
    using Substitutions = std::unordered_map<std::string, Type>;
    void registerDeclarations(const ASTNode& node, NamespaceScope& scope, bool registerRootVariables);
    void registerType(const ASTNode& node, NamespaceScope& scope);
    void resolveTypes(const ASTNode& node, NamespaceScope& scope, std::unordered_set<std::string> parameters);
    void resolveType(Type type, NamespaceScope& scope, const std::unordered_set<std::string>& parameters, const Token& token);
    void prepareEnums();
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
    std::string globalPointerInitializer(const ASTNode& node, const TypeInfo& type) const;
    struct GlobalAddress {
        std::shared_ptr<TypeInfo> type;
        std::string operand;
        bool writable;
    };
    GlobalAddress globalAddress(const ASTNode& node) const;

    std::string emitGlobal(const ASTNode& node);

    static std::runtime_error error(const Token& token, const std::string& message);
    std::string registerName();
    std::string blockName();
    void startBlock(const std::string& name);
    void branch(const std::string& destination);
    enum class BindingKind { Missing, Variable, OuterVariable, Function, Type, EnumMember, Field, Method };
    struct Binding {
        BindingKind kind = BindingKind::Missing;
        const Variable* variable = nullptr;
        FunctionSymbol function{nullptr, ""};
        const Symbol* symbol = nullptr;
    };
    Binding resolveName(const std::string& name, const std::vector<Token>& qualifiers = {}) const;
    [[noreturn]] void captureError(const Token& token) const;
    Variable findVariable(const ASTNode& node) const;
    std::string captureAddress(const ASTNode* declaration, const Token& token) const;
    Value emitCall(const ASTNode& call);
    Value emitFunctionCall(const ASTNode& definition, std::string callee, const Token& token,
                           const std::vector<std::unique_ptr<ASTNode>>& arguments, bool direct,
                           const std::vector<std::shared_ptr<TypeInfo>>& types = {}, const std::string& receiver = "");
    Value readVariable(const Variable& variable);
    std::string loadAggregate(const Value& array);
    static ValueType valueType(const TypeInfo& type);
    static std::string scalarType(ValueType type);
    std::string llvmType(const TypeInfo& type) const;
    std::size_t typeSize(const TypeInfo& type) const;
    struct ElementAddress {
        std::shared_ptr<TypeInfo> type;
        std::string address;
        bool writable;
        const ASTNode* field = nullptr;
        Origin origin = Origin::Unknown;
        const ASTNode* declaration = nullptr;
        const ASTNode* lifetime = nullptr;
    };
    ElementAddress emitAddress(const ASTNode& node);
    Value dereference(const ASTNode& node);
    void refinePointers(const ASTNode& condition, bool truth);
    bool conditionMayCall(const ASTNode& node) const;
    std::string pointerPath(const ASTNode& node) const;
    void applyMemoryFact(const ASTNode& node, Value& value) const;
    void invalidatePointerFacts();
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
    void emitStaticIf(const ASTNode& node);
    void requireStandard(const Token& token, const std::string& feature) const;
    std::string diagnosticMessage(const ASTNode& call) const;
    static std::string floatingOperand(double value, ValueType type);
    Value numericLiteral(const Token& token, std::optional<ValueType> expected, bool negative = false);
    std::optional<ValueType> numericHint(const ASTNode& node) const;
    Value emitExpression(const ASTNode& node, std::optional<ValueType> expected = std::nullopt);
    void emitPrintValue(const ASTNode& node);
    Value emitInput(const ASTNode& node, std::optional<ValueType> expected);
    std::string addStringLiteral(const std::string& value);
    Value checkedArithmetic(const Token& token, const std::string& operation, const Value& left, const Value& right);

    bool canWiden(ValueType from, ValueType to) const;
    Value widen(Value value, ValueType target, const Token& token);
    Value emitBinary(const Token& token, Value left, Value right);
    bool matches(const Value& value, const TypeInfo& type) const;
    std::string valueLLVM(const Value& value) const;
    Value enumValue(const Symbol& symbol, const Token& token);
    FunctionSymbol enumFunction(const Symbol& symbol, const Token& token);
    Value construct(const Type& type, const Token& token, const std::vector<std::unique_ptr<ASTNode>>& arguments, bool aggregate);
    Value copyObject(const Type& type, const Value& source, const Token& token, const std::string& destination);
    void copyArray(const Type& type, const std::string& source, const std::string& destination, const Token& token);
    void initializeFields(const Type& type, const std::string& address, const std::vector<std::unique_ptr<ASTNode>>* initializers = nullptr, bool partial = false);
    void defaultInitialize(const Type& type, const Token& token, const std::string& address);
    ElementAddress fieldAddress(const Value& object, const Token& name);
    Value readField(const ElementAddress& field);
    Value emitMethodCall(const ASTNode& node);
    bool needsDestruction(const TypeInfo& type) const;
    void destroy(const TypeInfo& type, const std::string& address);
    void destroyScope(std::size_t depth);
    void destroyTemporaries(std::size_t depth = 0);
    void consumeTemporary(const Value& value);
    void prepareMethods();
    void propagateMethodMutations();
    void initializeGlobals();
    bool containsObject(const TypeInfo& type) const;
    void validateObjectLayout(const TypeInfo& type, std::unordered_set<const ASTNode*>& visiting) const;
    std::string selfAddress_;
    std::unordered_set<std::string> selfDerived_;
    bool initializingFields_ = false;
};

} // namespace c4r
