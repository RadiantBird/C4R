#include "Parser.hpp"
#include "Lexer.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace c4r {

Parser::Parser(std::vector<Token> tokens, std::vector<std::string> visibleTypeNames)
    : tokens_(std::move(tokens)), declaredTypeNames_(std::move(visibleTypeNames)) {
    if (tokens_.empty() || tokens_.back().type != EndOfFile) {
        throw std::invalid_argument("Token stream must end with EOF");
    }
    for (std::size_t i = 0; i + 1 < tokens_.size(); ++i) {
        if ((tokens_[i].text == "class" || tokens_[i].text == "struct" || tokens_[i].text == "enum") &&
            tokens_[i + 1].type == Identifier) {
            declaredTypeNames_.push_back(tokens_[i + 1].text);
        }
    }
}

std::unique_ptr<ASTNode> Parser::parse() {
    auto program = makeNode(NodeType::Program, current());
    while (current().type != EndOfFile) {
        if (current().text == "import") {
            appendNode(*program, parseImport());
            continue;
        }
        appendNode(*program, parseNamespaceMember());
    }
    return program;
}

std::vector<std::string> Parser::importedPaths(const std::vector<Token>& tokens) {
    Parser parser(tokens);
    std::vector<std::string> paths;
    std::size_t depth = 0;
    while (parser.current().type != EndOfFile) {
        if (parser.current().text == "{") {
            ++depth;
            ++parser.position_;
            continue;
        }
        if (parser.current().text == "}") {
            if (depth != 0) {
                --depth;
            }
            ++parser.position_;
            continue;
        }
        if (depth == 0 && parser.current().text == "import") {
            paths.push_back(parser.parseImport()->token.text);
            continue;
        }
        ++parser.position_;
    }
    return paths;
}

std::unique_ptr<ASTNode> Parser::parseImport() {
    Token importToken = consume(Keyword, "import", "Expected import");
    std::string path;
    if (current().type == String) {
        path = decodeString(current().text, String);
        ++position_;
    }
    else {
        consume(Operator, "<", "Expected '<' or string after import");
        while (current().type != EndOfFile && current().text != ">") {
            path += current().text;
            ++position_;
        }
        if (path.empty()) {
            error("Import path cannot be empty");
        }
        consume(Operator, ">", "Expected '>' after import path");
    }
    if (path.empty()) {
        error("Import path cannot be empty");
    }
    if (current().text == ";") {
        ++position_;
    }
    importToken.text = std::move(path);
    return makeNode(NodeType::ImportDeclaration, importToken);
}

std::unique_ptr<ASTNode> Parser::parseEmbeddedExpression(std::string source) {
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto expression = parser.parseExpression();
    if (parser.current().type != EndOfFile) { parser.error("Unexpected token in format expression"); }
    return expression;
}

void Parser::appendNode(ASTNode& parent, std::unique_ptr<ASTNode> node) {
    if (!node) { return; }
    if (node->type == NodeType::DeclarationGroup) {
        for (auto& child : node->children) {
            child->access = node->access;
            parent.children.push_back(std::move(child));
        }
    }
    else { parent.children.push_back(std::move(node)); }
}

const Token& Parser::current() const { return tokens_[position_]; }

std::size_t Parser::closingBrace(std::size_t opening) const {
    std::size_t depth = 0;
    for (std::size_t i = opening; i < tokens_.size(); ++i) {
        if (tokens_[i].text == "{") {
            ++depth;
        }
        else if (tokens_[i].text == "}") {
            --depth;
            if (depth == 0) {
                return i;
            }
        }
    }
    return tokens_.size() - 1;
}

std::unique_ptr<ASTNode> Parser::parseNamespaceMember() {
    if (current().text == "namespace") {
        return parseNamespace();
    }
    if (current().text == "{") {
        std::size_t end = closingBrace(position_);
        if (end + 2 < tokens_.size() && tokens_[end + 1].text == "namespace" &&
            tokens_[end + 2].type == Identifier &&
            (end + 3 >= tokens_.size() || tokens_[end + 3].text != "{")) {
            return parseNamespace();
        }
    }
    return parseStatement();
}

std::unique_ptr<ASTNode> Parser::parseNamespace() {
    std::optional<Token> prefix;
    if (current().text == "namespace") {
        ++position_;
        prefix = consume(Identifier, "", "Expected namespace name");
    }
    consume(Punctuation, "{", "Expected '{'");
    auto node = makeNode(NodeType::NamespaceDefinition, prefix.value_or(current()));
    AccessLevel access = AccessLevel::Public;
    while (current().type != EndOfFile && current().text != "}") {
        auto member = parseScopedMember(access, nullptr);
        if (member) {
            appendNode(*node, std::move(member));
        }
    }
    Token close = consume(Punctuation, "}", "Expected '}'");
    bool suffix = false;
    if (current().text == "namespace" && position_ + 1 < tokens_.size() && tokens_[position_ + 1].type == Identifier) {
        std::size_t following = position_ + 2;
        suffix = following >= tokens_.size() || tokens_[following].text != "{";
        // A matching suffix may precede a separately named postfix block.
        if (!suffix && prefix && prefix->text == tokens_[position_ + 1].text && close.line == current().line) {
            std::size_t end = closingBrace(following);
            if (end + 3 < tokens_.size() && tokens_[end + 1].text == "namespace" &&
                tokens_[end + 2].type == Identifier && tokens_[end + 3].text != "{") {
                suffix = true;
            }
        }
    }
    if (suffix) {
        ++position_;
        Token name = consume(Identifier, "", "Expected namespace name");
        if (prefix && prefix->text != name.text) {
            throw std::runtime_error("Namespace names do not match at " + std::to_string(name.line) + ":" + std::to_string(name.column));
        }
        node->token = std::move(name);
    }
    else if (!prefix) {
        error("Expected postfix namespace name");
    }
    return node;
}

AccessLevel Parser::parseAccess() {
    if (current().text == "public") { ++position_; return AccessLevel::Public; }
    if (current().text == "private") { ++position_; return AccessLevel::Private; }
    if (current().text == "friend") { ++position_; return AccessLevel::Friend; }
    if (current().text == "foe") { ++position_; return AccessLevel::Foe; }
    return AccessLevel::Default;
}

std::unique_ptr<ASTNode> Parser::parseScopedMember(AccessLevel& access, const Token* owner) {
    AccessLevel explicitAccess = parseAccess();
    if (explicitAccess == AccessLevel::Public || explicitAccess == AccessLevel::Private) {
        if (current().text == ":") {
            ++position_;
            access = explicitAccess;
            return {};
        }
    }
    else if (explicitAccess == AccessLevel::Friend || explicitAccess == AccessLevel::Foe) {
        Token target = consume(Identifier, "", "Expected access target");
        auto rule = makeNode(NodeType::AccessRule, target);
        rule->access = explicitAccess;
        consume(Punctuation, ";", "Expected ';'");
        return rule;
    }
    std::unique_ptr<ASTNode> member;
    if (owner) {
        member = parseObjectMember(*owner);
    }
    else {
        member = parseNamespaceMember();
    }
    member->access = access;
    if (explicitAccess != AccessLevel::Default) {
        member->access = explicitAccess;
    }
    return member;
}

std::unique_ptr<ASTNode> Parser::parseObjectMember(const Token& owner) {
    if (current().text == "class" || current().text == "struct" || current().text == "enum") {
        return parseStatement();
    }
    bool destructor = current().text == "~";
    if (destructor) {
        ++position_;
    }
    if (destructor || (current().text == owner.text && tokens_[position_ + 1].text == "(")) {
        Token name = consume(Identifier, "", "Expected constructor or destructor name");
        if (name.text != owner.text) {
            error("Destructor name must match its type");
        }
        auto result = parseFunction(std::make_shared<TypeInfo>(), name,
            NodeType::FunctionDefinition);
        result->type = NodeType::ConstructorDefinition;
        if (destructor) {
            result->type = NodeType::DestructorDefinition;
        }
        result->declaredType->isVoid = true;
        if (destructor && result->children.size() != 1) {
            error("Destructor cannot have parameters");
        }
        return result;
    }
    return parseDeclaration(true);
}

std::unique_ptr<ASTNode> Parser::parseTypeDefinition() {
    Token kind = tokens_[position_++];
    Token name = consume(Identifier, "", "Expected type name");
    NodeType type = NodeType::ClassDefinition;
    AccessLevel access = AccessLevel::Private;
    if (kind.text == "struct") {
        type = NodeType::StructDefinition;
        access = AccessLevel::Public;
    }
    auto node = makeNode(type, name);
    consume(Punctuation, "{", "Expected '{'");
    while (current().type != EndOfFile && current().text != "}") {
        auto member = parseScopedMember(access, &name);
        if (member) {
            appendNode(*node, std::move(member));
        }
    }
    consume(Punctuation, "}", "Expected '}'");
    if (current().text == ";") { ++position_; }
    return node;
}

std::unique_ptr<ASTNode> Parser::parseEnumDefinition() {
    ++position_;
    Token name = consume(Identifier, "", "Expected enum name");
    auto node = makeNode(NodeType::EnumDefinition, name);
    node->declaredType = std::make_shared<TypeInfo>();
    if (current().text == ":") {
        ++position_;
        if (current().text == "function") {
            ++position_;
            node->functionEnum = true;
        }
        node->declaredType = parseType();
    }
    consume(Punctuation, "{", "Expected '{'");
    AccessLevel access = AccessLevel::Public;
    while (current().type != EndOfFile && current().text != "}") {
        AccessLevel explicitAccess = parseAccess();
        if ((explicitAccess == AccessLevel::Public || explicitAccess == AccessLevel::Private) && current().text == ":") {
            ++position_;
            access = explicitAccess;
            continue;
        }
        if (explicitAccess == AccessLevel::Friend || explicitAccess == AccessLevel::Foe) {
            auto rule = makeNode(NodeType::AccessRule, consume(Identifier, "", "Expected access target"));
            rule->access = explicitAccess;
            consume(Punctuation, ";", "Expected ';'");
            node->children.push_back(std::move(rule));
            continue;
        }
        auto member = makeNode(NodeType::EnumMember, consume(Identifier, "", "Expected enum member"));
        member->access = access;
        if (explicitAccess != AccessLevel::Default) { member->access = explicitAccess; }
        if (current().text == "=") {
            ++position_;
            if (node->functionEnum && current().text == "var") {
                ++position_;
                Token function = consume(Identifier, "", "Expected function name");
                auto expression = parseFunction(node->declaredType, function, NodeType::FunctionExpression);
                for (std::size_t i = 0; i + 1 < expression->children.size(); ++i) {
                    if (expression->children[i]->declaredType->inferred) {
                        expression->children[i]->declaredType = node->declaredType;
                    }
                }
                member->children.push_back(std::move(expression));
            }
            else {
                member->children.push_back(parseExpression());
            }
        }
        node->children.push_back(std::move(member));
        if (current().text != ",") { break; }
        ++position_;
    }
    consume(Punctuation, "}", "Expected '}'");
    if (current().text == ";") { ++position_; }
    return node;
}

std::unique_ptr<ASTNode> Parser::parseName() {
    Token name = consume(Identifier, "", "Expected identifier");
    std::vector<Token> qualifiers;
    while (current().type == ScopeResolution) {
        qualifiers.push_back(std::move(name));
        ++position_;
        name = consume(Identifier, "", "Expected name after '::'");
    }
    auto node = makeNode(NodeType::Identifier, name);
    node->qualifiers = std::move(qualifiers);
    return node;
}

std::unique_ptr<ASTNode> Parser::makeNode(NodeType type, const Token& token) {
    return std::make_unique<ASTNode>(type, token, std::vector<std::unique_ptr<ASTNode>>{}, std::vector<Token>{});
}

[[noreturn]] void Parser::error(const std::string& message) const {
    std::string location;
    if (!current().sourcePath.empty()) {
        location = current().sourcePath + ":";
    }
    location += std::to_string(current().line) + ":" + std::to_string(current().column);
    throw std::runtime_error(message + " at " + location);
}

Token Parser::consume(TokenType type, std::string_view text, const std::string& message) {
    if (current().type != type || (!text.empty() && current().text != text)) {
        error(message);
    }
    return tokens_[position_++];
}

std::unique_ptr<ASTNode> Parser::parseStatement() {
    if (current().text == "import") {
        error("import declarations must be at file scope");
    }
    if (current().type == Identifier && current().text == "extern") {
        ++position_;
        consume(String, "\"C\"", "Expected extern \"C\"");
        auto type = parseType();
        Token name = consume(Identifier, "", "Expected external function name");
        return parseFunction(std::move(type), name, NodeType::FunctionDefinition, true);
    }
    if (current().text == "class" || current().text == "struct") {
        return parseTypeDefinition();
    }
    if (current().text == "enum") {
        return parseEnumDefinition();
    }
    if (current().type == Keyword && current().text == "capture") {
        auto node = makeNode(NodeType::CaptureDeclaration, tokens_[position_++]);
        for (;;) {
            node->operators.push_back(consume(Identifier, "", "Expected capture name"));
            if (current().text != ",") {
                break;
            }
            ++position_;
        }
        consume(Punctuation, ";", "Expected ';'");
        return node;
    }
    if (current().type == Keyword && current().text == "while") {
        auto node = makeNode(NodeType::WhileStatement, tokens_[position_++]);
        consume(Punctuation, "(", "Expected '('");
        node->children.push_back(parseExpression());
        consume(Punctuation, ")", "Expected ')'");
        node->children.push_back(parseBlock());
        return node;
    }
    if (current().type == Keyword && current().text == "if") {
        if (nextIsStaticIf()) {
            return parseStaticIf();
        }
        return parseIf(false);
    }
    if (current().type == Keyword && current().text == "return") {
        auto node = makeNode(NodeType::Return, tokens_[position_++]);
        if (current().text != ";") {
            node->children.push_back(parseExpression());
        }
        consume(Punctuation, ";", "Expected ';'");
        return node;
    }
    if (current().type == Punctuation && current().text == "{") {
        return parseBlock();
    }
    bool pointerDeclaration = false;
    std::size_t typeEnd = position_;
    while (typeEnd + 2 < tokens_.size() && tokens_[typeEnd + 1].type == ScopeResolution) { typeEnd += 2; }
    if (typeEnd != position_ && tokens_[typeEnd + 1].text == "*" &&
        std::find(declaredTypeNames_.begin(), declaredTypeNames_.end(), tokens_[typeEnd].text) != declaredTypeNames_.end()) {
        std::size_t end = typeEnd + 1;
        while (tokens_[end].text == "*") { ++end; }
        pointerDeclaration = tokens_[end].type == Identifier;
    }
    if ((TypeHandler::find(current().text) || current().text == "Array" || current().text == "List" || current().text == "string" ||
         std::find(declaredTypeNames_.begin(), declaredTypeNames_.end(), current().text) != declaredTypeNames_.end() ||
         std::find(typeNames_.begin(), typeNames_.end(), current().text) != typeNames_.end()) &&
        tokens_[position_ + 1].text == "*") {
        std::size_t end = position_ + 1;
        while (tokens_[end].text == "*") { ++end; }
        pointerDeclaration = tokens_[end].type == Identifier;
    }
    if (!pointerDeclaration && current().type == Identifier && tokens_[position_ + 1].text == "*") {
        std::size_t end = position_ + 1;
        while (tokens_[end].text == "*") { ++end; }
        if (tokens_[end].type == Identifier && tokens_[end + 1].text == "<") {
            std::size_t close = end + 2;
            while (close < tokens_.size() && tokens_[close].text != ">" && tokens_[close].text != ";") { ++close; }
            if (close + 1 < tokens_.size() && tokens_[close].text == ">" && tokens_[close + 1].text == "(") {
                pointerDeclaration = true;
            }
        }
    }
    if (pointerDeclaration || (current().text == "(" && tokens_[position_ + 1].text == "mut")) {
        return parseDeclaration();
    }
    if (current().text == "*" || current().text == "ack") {
        std::size_t start = position_;
        auto target = parseUnary();
        if (current().text == "=" || current().text == "+=" || current().text == "-=" ||
            current().text == "*=" || current().text == "/=" || current().text == "%=") {
            auto node = makeNode(NodeType::Assignment, target->token);
            node->operators.push_back(tokens_[position_++]);
            node->children.push_back(std::move(target));
            node->children.push_back(parseExpression());
            consume(Punctuation, ";", "Expected ';'");
            return node;
        }
        position_ = start;
        auto node = makeNode(NodeType::ExpressionStatement, current());
        node->children.push_back(parseExpression());
        consume(Punctuation, ";", "Expected ';'");
        return node;
    }
    std::size_t afterName = position_ + 1;
    while (afterName + 1 < tokens_.size() && tokens_[afterName].type == ScopeResolution &&
           tokens_[afterName + 1].type == Identifier) {
        afterName += 2;
    }
    if (current().type == Identifier && current().text != "Array" && current().text != "List" && current().text != "string" && current().text != "unsigned" &&
        tokens_[afterName].type != Identifier) {
        std::size_t start = position_;
        Token name = current();
        auto target = parseIndexes(parseCall(parseName()));
        if (current().type != Operator || (current().text != "=" && current().text != "+=" &&
            current().text != "-=" && current().text != "*=" && current().text != "/=" && current().text != "%=")) {
            position_ = start;
            auto node = makeNode(NodeType::ExpressionStatement, name);
            node->children.push_back(parseExpression());
            consume(Punctuation, ";", "Expected ';'");
            return node;
        }
        auto node = makeNode(NodeType::Assignment, name);
        node->operators.push_back(tokens_[position_++]);
        node->children.push_back(std::move(target));
        node->children.push_back(parseExpression());
        consume(Punctuation, ";", "Expected ';'");
        return node;
    }
    if (current().type == Integer || current().type == Floating || current().type == Character || (current().type == Operator && current().text == "-") ||
        (current().type == Punctuation && current().text == "(")) {
        auto node = makeNode(NodeType::ExpressionStatement, current());
        node->children.push_back(parseExpression());
        consume(Punctuation, ";", "Expected ';'");
        return node;
    }
    if (current().type == String || current().type == FormatString) {
        auto literal = parseExpression();
        Token printToken = literal->token;
        printToken.type = Identifier;
        printToken.text = "print";
        auto call = makeNode(NodeType::FunctionCall, printToken);
        call->children.push_back(std::move(literal));
        auto statement = makeNode(NodeType::ExpressionStatement, printToken);
        statement->children.push_back(std::move(call));
        consume(Punctuation, ";", "Expected ';'");
        return statement;
    }
    return parseDeclaration();
}

std::unique_ptr<ASTNode> Parser::parseBlock() {
    auto node = makeNode(NodeType::Block, consume(Punctuation, "{", "Expected '{'"));
    while (current().type != EndOfFile && current().text != "}") {
        appendNode(*node, parseStatement());
    }
    consume(Punctuation, "}", "Expected '}'");
    return node;
}

bool Parser::nextIsStaticIf() const {
    return position_ + 1 < tokens_.size() && tokens_[position_ + 1].text == "const";
}

std::unique_ptr<ASTNode> Parser::parseStaticIf() {
    Token token = consume(Keyword, "if", "Expected 'if'");
    consume(Keyword, "const", "Expected 'const'");
    auto node = makeNode(NodeType::StaticIf, token);
    consume(Punctuation, "(", "Expected '('");
    node->children.push_back(parseExpression());
    consume(Punctuation, ")", "Expected ')'");
    node->children.push_back(parseBlock());
    if (current().type == Keyword && current().text == "else") {
        ++position_;
        if (current().type == Keyword && current().text == "if") {
            if (!nextIsStaticIf()) {
                error("Static if else must use if const");
            }
            node->children.push_back(parseStaticIf());
        }
        else {
            node->children.push_back(parseBlock());
        }
    }
    return node;
}

std::unique_ptr<ASTNode> Parser::parseIf(bool expression) {
    Token token = consume(Keyword, "if", "Expected 'if'");
    NodeType type = NodeType::IfStatement;
    if (expression) {
        type = NodeType::IfExpression;
    }
    auto node = makeNode(type, token);
    consume(Punctuation, "(", "Expected '('");
    node->children.push_back(parseExpression());
    consume(Punctuation, ")", "Expected ')'");
    node->children.push_back(parseBlock());
    if (current().type == Keyword && current().text == "else") {
        ++position_;
        if (current().type == Keyword && current().text == "if") {
            auto block = makeNode(NodeType::Block, current());
            block->children.push_back(parseIf(false));
            node->children.push_back(std::move(block));
        }
        else {
            node->children.push_back(parseBlock());
        }
    }
    else if (expression) {
        error("If expression requires else");
    }
    return node;
}

std::unique_ptr<ASTNode> Parser::parseDeclaration(bool field) {
    bool isMutable = false;
    bool isConstant = false;
    if (current().type == Keyword && current().text == "mut") {
        ++position_;
        isMutable = true;
    }
    else if (current().type == Keyword && current().text == "const") {
        ++position_;
        isConstant = true;
    }
    std::shared_ptr<TypeInfo> type;
    if (current().type == Keyword && current().text == "function") {
        ++position_;
        if (current().type != Keyword || (current().text != "auto" && current().text != "var" && current().text != "let")) {
            throw std::runtime_error("Error: 'function' belongs in a variable or constant declaration, not a function definition.");
        }
        ++position_;
        type = std::make_shared<TypeInfo>();
        type->isFunction = true;
    }
    else {
        type = parseType();
    }
    Token name = consume(Identifier, "", "Expected identifier");
    if (current().text == "(" || current().text == "<") {
        if (isMutable || type->isFunction) {
            error("Function definitions cannot be mutable");
        }
        return parseFunction(std::move(type), name, NodeType::FunctionDefinition);
    }
    if (type->isVoid) {
        error("Variable cannot have void type");
    }
    auto declaration = makeNode(NodeType::VariableDeclaration, name);
    declaration->mutableVariable = isMutable;
    declaration->constantVariable = isConstant;
    declaration->declaredType = std::move(type);
    if (field && current().text == ";") {
        ++position_;
        return declaration;
    }
    if (declaration->declaredType->isList && current().text == ";") {
        ++position_;
        return declaration;
    }
    if (current().text == "{") {
        declaration->children.push_back(parseInitializer());
    }
    else {
        consume(Operator, "=", "Expected '='");
        if (current().text == "{") {
            declaration->children.push_back(parseInitializer());
        }
        else {
        declaration->children.push_back(parseExpression());
        }
    }
    if (current().text == ",") {
        auto group = makeNode(NodeType::DeclarationGroup, name);
        auto sharedType = declaration->declaredType;
        group->children.push_back(std::move(declaration));
        while (current().text == ",") {
            ++position_;
            Token next = consume(Identifier, "", "Expected identifier");
            auto item = makeNode(NodeType::VariableDeclaration, next);
            item->mutableVariable = isMutable;
            item->constantVariable = isConstant;
            item->declaredType = sharedType;
            consume(Operator, "=", "Expected '='");
            if (current().text == "{") { item->children.push_back(parseInitializer()); }
            else { item->children.push_back(parseExpression()); }
            group->children.push_back(std::move(item));
        }
        consume(Punctuation, ";", "Expected ';'");
        return group;
    }
    consume(Punctuation, ";", "Expected ';'");
    return declaration;
}

std::unique_ptr<ASTNode> Parser::parseFunction(std::shared_ptr<TypeInfo> type, const Token& name, NodeType kind, bool externalC) {
    auto function = makeNode(kind, name);
    function->declaredType = std::move(type);
    function->externalC = externalC;
    const auto scopeStart = typeNames_.size();
    if (current().text == "<") {
        if (kind == NodeType::FunctionExpression) {
            error("Generic function expressions are not supported");
        }
        ++position_;
        for (;;) {
            Token parameter = consume(Identifier, "", "Expected type parameter");
            if (parameter.text == "Array" || parameter.text == "List" || std::find(typeNames_.begin() + scopeStart, typeNames_.end(), parameter.text) != typeNames_.end()) {
                error("Invalid or duplicate type parameter '" + parameter.text + "'");
            }
            typeNames_.push_back(parameter.text);
            function->typeParameters.push_back(std::move(parameter));
            if (current().text != ",") {
                break;
            }
            ++position_;
        }
        consume(Operator, ">", "Expected '>'");
    }
    consume(Punctuation, "(", "Expected '('");
    if (current().text != ")") {
        for (;;) {
            bool mutableParameter = false;
            if (current().type == Keyword && current().text == "mut") {
                ++position_;
                mutableParameter = true;
            }
            auto parameterType = parseType();
            Token parameterName = consume(Identifier, "", "Expected parameter name");
            auto parameter = makeNode(NodeType::Parameter, parameterName);
            parameter->declaredType = std::move(parameterType);
            parameter->mutableVariable = mutableParameter;
            function->children.push_back(std::move(parameter));
            if (current().text != ",") {
                break;
            }
            ++position_;
        }
    }
    consume(Punctuation, ")", "Expected ')'");
    if (externalC) {
        consume(Punctuation, ";", "Expected ';' after C function declaration");
    }
    else {
        function->children.push_back(parseBlock());
    }
    typeNames_.resize(scopeStart);
    return function;
}

std::shared_ptr<TypeInfo> Parser::parseType() {
    auto type = parseTypeAtom();
    while (current().text == "*") {
        ++position_;
        auto pointer = std::make_shared<TypeInfo>();
        pointer->pointeeMutable = type->qualifiedMutable;
        type->qualifiedMutable = false;
        pointer->pointee = std::move(type);
        type = std::move(pointer);
    }
    return type;
}

std::shared_ptr<TypeInfo> Parser::parseTypeAtom() {
    if (current().text == "(") {
        ++position_;
        bool mutableType = false;
        if (current().text == "mut") { ++position_; mutableType = true; }
        auto type = parseType();
        consume(Punctuation, ")", "Expected ')'");
        type->qualifiedMutable = mutableType;
        return type;
    }
    if (current().type == Keyword && current().text == "void") {
        ++position_;
        auto type = std::make_shared<TypeInfo>();
        type->isVoid = true;
        return type;
    }
    if (current().type == Identifier && current().text == "unichar") {
        ++position_;
        auto element = std::make_shared<TypeInfo>();
        element->scalar = ScalarKind::Int8;
        auto type = std::make_shared<TypeInfo>();
        type->element = std::move(element);
        type->isList = true;
        return type;
    }
    if (current().type == Identifier && current().text == "string") {
        ++position_;
        auto element = std::make_shared<TypeInfo>();
        element->element = std::make_shared<TypeInfo>();
        element->element->scalar = ScalarKind::Int8;
        element->isList = true;
        auto type = std::make_shared<TypeInfo>();
        type->element = std::move(element);
        type->isList = true;
        return type;
    }
    std::string scalarName = current().text;
    std::size_t scalarTokens = 1;
    if (scalarName == "unsigned" && position_ + 1 < tokens_.size()) {
        scalarName += " " + tokens_[position_ + 1].text;
        scalarTokens = 2;
    }
    auto scalar = TypeHandler::find(scalarName);
    if (scalar) {
        auto type = std::make_shared<TypeInfo>();
        type->scalar = *scalar;
        type->isBool = *scalar == ScalarKind::Bool;
        position_ += scalarTokens;
        return type;
    }
    if (current().type == Keyword && (current().text == "auto" || current().text == "var" || current().text == "let")) {
        ++position_;
        auto type = std::make_shared<TypeInfo>();
        type->inferred = true;
        return type;
    }
    if (current().type == Identifier && current().text != "Array" && current().text != "List") {
        auto type = std::make_shared<TypeInfo>();
        Token name = tokens_[position_++];
        while (current().type == ScopeResolution) {
            type->qualifiers.push_back(std::move(name));
            ++position_;
            name = consume(Identifier, "", "Expected type name");
        }
        type->parameterName = name.text;
        return type;
    }
    bool listType = current().text == "List";
    consume(Identifier, listType ? "List" : "Array", "Expected type");
    consume(Operator, "<", "Expected '<'");
    auto element = parseType();
    if (element->isVoid) {
        error("Container element cannot have void type");
    }
    if (listType) {
        consume(Operator, ">", "Expected '>'");
        auto type = std::make_shared<TypeInfo>();
        type->element = std::move(element);
        type->isList = true;
        return type;
    }
    consume(Punctuation, ",", "Expected ','");
    Token length = consume(Integer, "", "Expected positive array length");
    std::size_t size = 0;
    auto parsed = std::from_chars(length.text.data(), length.text.data() + length.text.size(), size);
    if (parsed.ec != std::errc{} || size == 0 || size > 2147483647) {
        throw std::runtime_error("Invalid array length at " + std::to_string(length.line) + ":" + std::to_string(length.column));
    }
    consume(Operator, ">", "Expected '>'");
    return std::make_shared<TypeInfo>(std::move(element), size);
}

std::unique_ptr<ASTNode> Parser::parseInitializer() {
    auto node = makeNode(NodeType::ArrayInitializer, consume(Punctuation, "{", "Expected '{'"));
    if (current().text != "}") {
        for (;;) {
            if (current().text == "{") {
                node->children.push_back(parseInitializer());
            }
            else {
                node->children.push_back(parseExpression());
            }
            if (current().text != ",") {
                break;
            }
            ++position_;
        }
    }
    consume(Punctuation, "}", "Expected '}'");
    return node;
}

std::unique_ptr<ASTNode> Parser::parseIndexes(std::unique_ptr<ASTNode> base) {
    while (current().text == "[" || current().text == "." || current().text == "->") {
        if (current().text == "->") {
            Token op = tokens_[position_++];
            op.text = "*";
            auto dereference = makeNode(NodeType::UnaryExpression, op);
            dereference->children.push_back(std::move(base));
            auto member = makeNode(NodeType::MemberAccess, consume(Identifier, "", "Expected member name"));
            member->children.push_back(std::move(dereference));
            base = parseCall(std::move(member));
            continue;
        }
        if (current().text == ".") {
            ++position_;
            auto member = makeNode(NodeType::MemberAccess, consume(Identifier, "", "Expected member name"));
            member->children.push_back(std::move(base));
            base = parseCall(std::move(member));
            continue;
        }
        auto node = makeNode(NodeType::Index, tokens_[position_++]);
        node->children.push_back(std::move(base));
        node->children.push_back(parseExpression());
        consume(Punctuation, "]", "Expected ']'");
        base = std::move(node);
    }
    return base;
}

std::unique_ptr<ASTNode> Parser::parseCall(std::unique_ptr<ASTNode> base) {
    std::vector<std::shared_ptr<TypeInfo>> types;
    if (current().text == "<") {
        const auto saved = position_++;
        while (TypeHandler::find(current().text) || current().text == "unsigned" || current().text == "Array" || current().text == "List" || current().text == "string" ||
               std::find(typeNames_.begin(), typeNames_.end(), current().text) != typeNames_.end() ||
               std::find(declaredTypeNames_.begin(), declaredTypeNames_.end(), current().text) != declaredTypeNames_.end() ||
               (current().type == Identifier && tokens_[position_ + 1].type == ScopeResolution)) {
            types.push_back(parseType());
            if (current().text != ",") {
                break;
            }
            ++position_;
            if (current().text == ">") {
                error("Expected type argument");
            }
        }
        if (types.empty() || current().text != ">" || tokens_[position_ + 1].text != "(") {
            position_ = saved;
            return base;
        }
        ++position_;
    }
    if (current().type == Punctuation && current().text == "(") {
        auto call = makeNode(NodeType::FunctionCall, base->token);
        if (base->type == NodeType::MemberAccess) {
            call->type = NodeType::MethodCall;
            call->receiver = std::move(base->children[0]);
        }
        call->qualifiers = std::move(base->qualifiers);
        call->typeArguments = std::move(types);
        ++position_;
        if (current().text != ")") {
            for (;;) {
                call->children.push_back(parseExpression());
                if (current().text != ",") {
                    break;
                }
                ++position_;
            }
        }
        consume(Punctuation, ")", "Expected ')'");
        return call;
    }
    return base;
}

std::unique_ptr<ASTNode> Parser::parseExpression() {
    auto left = parseBitAnd();
    while (current().text == "&&") {
        auto expression = makeNode(NodeType::BinaryExpression, tokens_[position_++]);
        expression->children.push_back(std::move(left));
        expression->children.push_back(parseBitAnd());
        left = std::move(expression);
    }
    return left;
}

std::unique_ptr<ASTNode> Parser::parseBitAnd() {
    auto left = parseComparison();
    while (current().text == "&") {
        auto expression = makeNode(NodeType::BinaryExpression, tokens_[position_++]);
        expression->children.push_back(std::move(left));
        expression->children.push_back(parseComparison());
        left = std::move(expression);
    }
    return left;
}

std::unique_ptr<ASTNode> Parser::parseComparison() {
    auto left = parseSum();
    std::unique_ptr<ASTNode> chain;
    while (current().type == Operator && (current().text == "==" || current().text == "!=" ||
           current().text == "<" || current().text == ">" || current().text == "<=" || current().text == ">=")) {
        Token op = tokens_[position_++];
        if (!chain) {
            chain = makeNode(NodeType::ChainedComparison, op);
            chain->children.push_back(std::move(left));
        }
        chain->operators.push_back(std::move(op));
        chain->children.push_back(parseSum());
    }
    if (chain) {
        return chain;
    }
    return left;
}

std::unique_ptr<ASTNode> Parser::parseSum() {
    auto left = parseTerm();
    while (current().type == Operator && (current().text == "+" || current().text == "-")) {
        Token op = tokens_[position_++];
        auto expression = makeNode(NodeType::BinaryExpression, op);
        expression->children.push_back(std::move(left));
        expression->children.push_back(parseTerm());
        left = std::move(expression);
    }
    return left;
}

std::unique_ptr<ASTNode> Parser::parseTerm() {
    auto left = parseUnary();
    while (current().type == Operator && (current().text == "*" || current().text == "/" || current().text == "%")) {
        Token op = tokens_[position_++];
        auto expression = makeNode(NodeType::BinaryExpression, op);
        expression->children.push_back(std::move(left));
        expression->children.push_back(parseUnary());
        left = std::move(expression);
    }
    return left;
}

std::unique_ptr<ASTNode> Parser::parseUnary() {
    if ((current().type == Operator && (current().text == "-" || current().text == "*" || current().text == "&")) ||
        current().text == "ack") {
        auto node = makeNode(NodeType::UnaryExpression, tokens_[position_++]);
        node->children.push_back(parseUnary());
        return node;
    }
    auto left = parseIndexes(parsePrimary());
    if (current().text == "`") {
        auto node = makeNode(NodeType::BinaryExpression, tokens_[position_++]);
        node->children.push_back(std::move(left));
        node->children.push_back(parseUnary());
        return node;
    }
    return left;
}

std::unique_ptr<ASTNode> Parser::parsePrimary() {
    if (current().text == "nullptr") {
        return makeNode(NodeType::NullLiteral, tokens_[position_++]);
    }
    if (current().text == "true" || current().text == "false") {
        return makeNode(NodeType::BooleanLiteral, tokens_[position_++]);
    }
    if (TypeHandler::find(current().text) || current().text == "unsigned") {
        auto type = parseType();
        Token name = consume(Identifier, "", "Expected function name");
        return parseFunction(std::move(type), name, NodeType::FunctionExpression);
    }
    if (current().type == Keyword && current().text == "if") {
        if (nextIsStaticIf()) {
            error("Static if is a statement");
        }
        return parseIf(true);
    }
    if (current().type == Integer) {
        return makeNode(NodeType::IntegerLiteral, tokens_[position_++]);
    }
    if (current().type == Floating) {
        return makeNode(NodeType::FloatingLiteral, tokens_[position_++]);
    }
    if (current().type == Character) {
        return makeNode(NodeType::CharacterLiteral, tokens_[position_++]);
    }
    if (current().type == String || current().type == CString) {
        Token literal = tokens_[position_++];
        return makeNode(literal.type == CString ? NodeType::CStringLiteral : NodeType::StringLiteral, literal);
    }
    if (current().type == FormatString) {
        Token token = tokens_[position_++];
        auto node = makeNode(NodeType::FormatStringLiteral, token);
        std::string_view body(token.text.data() + 2, token.text.size() - 3);
        std::string segment;
        for (std::size_t i = 0; i < body.size(); ++i) {
            if (body[i] == '{' && i + 1 < body.size() && body[i + 1] == '{') {
                segment.push_back('{');
                ++i;
                continue;
            }
            if (body[i] == '}' && i + 1 < body.size() && body[i + 1] == '}') {
                segment.push_back('}');
                ++i;
                continue;
            }
            if (body[i] != '{') {
                if (body[i] == '}') { error("Unmatched '}' in format string"); }
                segment.push_back(body[i]);
                continue;
            }
            if (!segment.empty()) {
                auto part = makeNode(NodeType::StringSegment, token);
                part->token.text = std::move(segment);
                node->children.push_back(std::move(part));
                segment.clear();
            }
            std::size_t start = ++i;
            std::size_t depth = 1;
            char quote = 0;
            bool escaped = false;
            for (; i < body.size() && depth != 0; ++i) {
                char value = body[i];
                if (quote != 0) {
                    if (!escaped && value == quote) { quote = 0; }
                    if (!escaped && value == '\\') { escaped = true; }
                    else { escaped = false; }
                    continue;
                }
                if (value == '"' || value == '\'') { quote = value; continue; }
                if (value == '{') { ++depth; }
                else if (value == '}') { --depth; }
            }
            if (depth != 0) { error("Unclosed format expression"); }
            std::size_t end = i - 1;
            if (start == end) { error("Empty format expression"); }
            node->children.push_back(parseEmbeddedExpression(std::string(body.substr(start, end - start))));
            --i;
        }
        if (!segment.empty()) {
            auto part = makeNode(NodeType::StringSegment, token);
            part->token.text = std::move(segment);
            node->children.push_back(std::move(part));
        }
        return node;
    }
    if (current().type == Identifier) {
        return parseCall(parseName());
    }
    if (current().type == Punctuation && current().text == "(") {
        ++position_;
        auto expression = parseExpression();
        consume(Punctuation, ")", "Expected ')'");
        return expression;
    }
    error("Expected operand");
}

} // namespace c4r
