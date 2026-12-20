#pragma once

#include "Token.hpp"
#include "TypeHandler.hpp"
#include <memory>
#include <vector>

namespace c4r {

enum class NodeType {
    Program,
    NamespaceDefinition,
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
    IfExpression,
    Return,
    UnaryExpression,
    ChainedComparison,
    BinaryExpression,
    IntegerLiteral,
    FloatingLiteral,
    CharacterLiteral,
    BooleanLiteral,
    Identifier
};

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
};

} // namespace c4r
