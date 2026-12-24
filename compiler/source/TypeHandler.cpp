#include "TypeHandler.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace c4r {

bool TypeHandler::equal(const TypeInfo& left, const TypeInfo& right) {
    return identity(left) == identity(right);
}

const ScalarType& TypeHandler::get(ScalarKind kind) {
    for (const auto& type : types_) {
        if (type.kind == kind) {
            return type;
        }
    }
    throw std::logic_error("Unknown scalar type");
}

std::optional<ScalarKind> TypeHandler::find(std::string_view name) {
    for (const auto& alias : aliases_) {
        if (alias.first == name) {
            return alias.second;
        }
    }
    for (const auto& type : types_) {
        if (type.name == name) {
            return type.kind;
        }
    }
    return std::nullopt;
}

bool TypeHandler::integer(ScalarKind kind) {
    if (kind == ScalarKind::Array || kind == ScalarKind::Function || kind == ScalarKind::Object || kind == ScalarKind::Enum ||
        kind == ScalarKind::Pointer || kind == ScalarKind::Null) {
        return false;
    }
    const auto& type = get(kind);
    return type.bits > 1 && !type.isFloating && kind != ScalarKind::UniChar;
}

bool TypeHandler::floating(ScalarKind kind) {
    return kind == ScalarKind::Float || kind == ScalarKind::Double;
}

bool TypeHandler::fits(ScalarKind kind, const BigInteger& value) {
    const auto& type = get(kind);
    BigInteger limit = BigInteger::power(2, type.bits);
    if (type.isSigned) {
        limit = limit / 2;
        return value >= -limit && value < limit;
    }
    return value >= 0 && value < limit;
}

std::string TypeHandler::identity(const TypeInfo& type) {
if (type.pointee) {
    std::string result = "(";
    if (type.pointeeMutable) { result += "mut "; }
    return result + identity(*type.pointee) + ")*";
}
if (type.declaration) {
    return type.userName;
}
if (type.element) {
    if (type.isList) { return "List<" + identity(*type.element) + ">"; }
    return "Array<" + identity(*type.element) + "," + std::to_string(type.length) + ">";
}
if (!type.parameterName.empty()) {
    return type.parameterName;
}
if (type.isVoid) {
    return "void";
}
if (type.isBool) {
    return "bool";
}
return std::string(get(type.scalar).name);
}

} // namespace c4r
