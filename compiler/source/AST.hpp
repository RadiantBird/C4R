#pragma once

#include "Token.hpp"
#include "TypeHandler.hpp"
#include <memory>
#include <vector>

namespace c4r {

enum class NodeType {
    Program,
    ImportDeclaration,
    NamespaceDefinition,
    ClassDefinition,
    StructDefinition,
    EnumDefinition,
    EnumMember,
    AccessRule,
    ConstructorDefinition,
    DestructorDefinition,
    MemberAccess,
    MethodCall,
    FunctionDefinition,
    FunctionExpression,
    FunctionCall,
    Parameter,
    CaptureDeclaration,
    ExpressionStatement,
    VariableDeclaration,
    Assignment,
    ArrayInitializer,
    Index,
    WhileStatement,
    Block,
    IfStatement,
    StaticIf,
    IfExpression,
    Return,
    UnaryExpression,
    ChainedComparison,
    BinaryExpression,
    IntegerLiteral,
    FloatingLiteral,
    CharacterLiteral,
    StringLiteral,
    CStringLiteral,
    FormatStringLiteral,
    StringSegment,
    BooleanLiteral,
    NullLiteral,
    DeclarationGroup,
    Identifier
};

enum class AccessLevel { Default, Public, Private, Friend, Foe };

struct ASTNode {
    NodeType type;
    Token token;
    std::vector<std::unique_ptr<ASTNode>> children;
    std::vector<Token> operators;
    bool mutableVariable = false;
    bool constantVariable = false;
    std::shared_ptr<TypeInfo> declaredType;
    std::vector<Token> typeParameters;
    std::vector<std::shared_ptr<TypeInfo>> typeArguments;
    std::vector<Token> qualifiers;
    AccessLevel access = AccessLevel::Default;
    bool functionEnum = false;
    bool externalC = false;
    bool noStd = false;
    std::unique_ptr<ASTNode> receiver;
};

} // namespace c4r
