#pragma once

#include "BigInteger.hpp"
#include "Token.hpp"
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace c4r {

enum class ScalarKind {
    Int32, Int = Int32, Int8, Int16, Int64, UInt8, UInt16, UInt32, UInt64, Float, Double, Bool, UniChar, Void, Array, Function, Object, Enum, Pointer, Null
};

struct TypeInfo;
struct ASTNode;

struct ScalarType {
    ScalarKind kind;
    std::string_view name;
    std::string_view llvm;
    unsigned bits;
    bool isSigned;
    bool isFloating;
};

class TypeHandler {
public:
    static constexpr unsigned pointerBits = 64;
    static std::string identity(const TypeInfo& type);
    static bool equal(const TypeInfo& left, const TypeInfo& right);

    static const ScalarType& get(ScalarKind kind);

    static std::optional<ScalarKind> find(std::string_view name);

    static bool integer(ScalarKind kind);

    static bool floating(ScalarKind kind);

    static bool fits(ScalarKind kind, const BigInteger& value);

private:
    static constexpr std::array<std::pair<std::string_view, ScalarKind>, 18> aliases_ = {{
        {"char", ScalarKind::Int8}, {"i8", ScalarKind::Int8},
        {"short", ScalarKind::Int16}, {"i16", ScalarKind::Int16},
        {"int", ScalarKind::Int32}, {"i32", ScalarKind::Int32},
        {"long", ScalarKind::Int64}, {"i64", ScalarKind::Int64},
        {"unsigned char", ScalarKind::UInt8}, {"u8", ScalarKind::UInt8},
        {"unsigned short", ScalarKind::UInt16}, {"u16", ScalarKind::UInt16},
        {"unsigned int", ScalarKind::UInt32}, {"u32", ScalarKind::UInt32},
        {"unsigned long", ScalarKind::UInt64}, {"u64", ScalarKind::UInt64}
    }};
    static constexpr std::array<ScalarType, 13> types_ = {{
        {ScalarKind::Int32, "int32", "i32", 32, true, false},
        {ScalarKind::Int8, "int8", "i8", 8, true, false},
        {ScalarKind::Int16, "int16", "i16", 16, true, false},
        {ScalarKind::Int64, "int64", "i64", 64, true, false},
        {ScalarKind::UInt8, "uint8", "i8", 8, false, false},
        {ScalarKind::UInt16, "uint16", "i16", 16, false, false},
        {ScalarKind::UInt32, "uint32", "i32", 32, false, false},
        {ScalarKind::UInt64, "uint64", "i64", 64, false, false},
        {ScalarKind::Float, "float", "float", 32, true, true},
        {ScalarKind::Double, "double", "double", 64, true, true},
        {ScalarKind::Bool, "bool", "i1", 1, false, false},
        {ScalarKind::UniChar, "unichar", "i32", 32, false, false},
        {ScalarKind::Void, "void", "void", 0, false, false}
    }};
};

struct TypeInfo {
    TypeInfo() = default;
    TypeInfo(std::shared_ptr<TypeInfo> elementType, std::size_t count) : element(std::move(elementType)), length(count) {}
    std::shared_ptr<TypeInfo> element;
    std::shared_ptr<TypeInfo> pointee;
    bool pointeeMutable = false;
    bool qualifiedMutable = false;
    std::size_t length = 0;
    bool isList = false;
    bool isVoid = false;
    bool isFunction = false;
    bool isBool = false;
    bool inferred = false;
    ScalarKind scalar = ScalarKind::Int32;
    std::string parameterName;
    std::vector<Token> qualifiers;
    const ASTNode* declaration = nullptr;
    std::string userName;
    bool userEnum = false;
};

} // namespace c4r
