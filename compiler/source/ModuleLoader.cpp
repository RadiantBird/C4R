#include "ModuleLoader.hpp"

#include "Lexer.hpp"
#include "Parser.hpp"
#include "PreProcessor.hpp"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace c4r {

ModuleLoader::ModuleLoader(std::filesystem::path compilerPath)
    : compilerPath_(std::move(compilerPath)) {}

Compilation ModuleLoader::load(const std::filesystem::path& sourcePath) {
    files_.clear();
    visited_.clear();
    typeNames_.clear();
    discover(sourcePath);

    Compilation compilation;
    compilation.modules.reserve(files_.size());
    for (std::size_t i = 0; i < files_.size(); ++i) {
        compilation.modules.push_back(parseFile(files_[i]));
        markNoStd(*compilation.modules.back(), files_[i].noStd);
        const bool entry = files_[i].path == canonicalPath(sourcePath);
        if (entry) {
            compilation.entry = i;
        }
        else if (!declarationOnly(*compilation.modules.back())) {
            throw std::runtime_error("Imported file '" + files_[i].path.string() +
                                     "' can only contain declarations");
        }
    }
    return compilation;
}

void ModuleLoader::discover(const std::filesystem::path& path) {
    const std::filesystem::path canonical = canonicalPath(path);
    const std::string key = canonical.generic_string();
    if (!visited_.insert(key).second) {
        return;
    }
    if (!std::filesystem::is_regular_file(canonical)) {
        throw std::runtime_error("Imported file does not exist '" + canonical.string() + "'");
    }

    SourceFile file;
    file.path = canonical;
    PreProcessor preprocessor;
    const PreprocessResult processed = preprocessor.process(readSource(canonical), canonical.string());
    file.noStd = processed.noStd;
    Lexer lexer(processed.source, canonical.string());
    file.tokens = lexer.tokenize();
    collectTypeNames(file.tokens, typeNames_);
    file.imports = Parser::importedPaths(file.tokens);
    const std::size_t index = files_.size();
    files_.push_back(std::move(file));

    for (const std::string& importName : files_[index].imports) {
        discover(resolveImport(importName, canonical));
    }
}

std::unique_ptr<ASTNode> ModuleLoader::parseFile(const SourceFile& file) const {
    try {
        Parser parser(file.tokens, typeNames_);
        return parser.parse();
    }
    catch (const std::exception& error) {
        const std::string message = error.what();
        if (message.find(file.path.string() + ":") != std::string::npos) {
            throw;
        }
        throw std::runtime_error(file.path.string() + ": " + message);
    }
}

std::filesystem::path ModuleLoader::resolveImport(const std::string& importName,
                                                   const std::filesystem::path& importer) const {
    const std::filesystem::path requested(importName);
    if (requested.is_absolute()) {
        return requested;
    }
    const std::filesystem::path relativeToImporter = importer.parent_path() / requested;
    if (std::filesystem::is_regular_file(relativeToImporter)) {
        return relativeToImporter;
    }
    const std::filesystem::path library = standardLibrary();
    if (!library.empty()) {
        if (requested == library.filename() && std::filesystem::is_regular_file(library)) {
            return library;
        }
        const std::filesystem::path relativeToLibrary = library.parent_path() / requested;
        if (std::filesystem::is_regular_file(relativeToLibrary)) {
            return relativeToLibrary;
        }
    }
    throw std::runtime_error("Imported file '" + importName + "' was not found from '" + importer.string() + "'");
}

std::filesystem::path ModuleLoader::standardLibrary() const {
    if (const char* configured = std::getenv("C4R_STDLIB"); configured != nullptr && configured[0] != '\0') {
        const std::filesystem::path path(configured);
        if (std::filesystem::is_directory(path)) {
            return path / "standard.c4r";
        }
        return path;
    }
    const std::filesystem::path relativeLibrary = std::filesystem::path("compiler") / "stdlib" / "standard.c4r";
    if (!compilerPath_.empty()) {
        const auto found = searchAncestors(compilerPath_, relativeLibrary);
        if (!found.empty()) {
            return found;
        }
        const auto besideCompiler = searchAncestors(compilerPath_, "standard.c4r");
        if (!besideCompiler.empty()) {
            return besideCompiler;
        }
    }
    const auto fromWorkingDirectory = searchAncestors(std::filesystem::current_path(), relativeLibrary);
    if (!fromWorkingDirectory.empty()) {
        return fromWorkingDirectory;
    }
    return searchAncestors(std::filesystem::current_path(), "standard.c4r");
}

std::string ModuleLoader::readSource(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Could not open imported file '" + path.string() + "'");
    }
    std::string source;
    source.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    if (input.bad()) {
        throw std::runtime_error("Could not read imported file '" + path.string() + "'");
    }
    return source;
}

std::filesystem::path ModuleLoader::canonicalPath(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::path result = std::filesystem::weakly_canonical(path, error);
    if (error) {
        result = std::filesystem::absolute(path).lexically_normal();
    }
    return result;
}

std::filesystem::path ModuleLoader::searchAncestors(const std::filesystem::path& start,
                                                    const std::filesystem::path& relative) {
    std::error_code error;
    std::filesystem::path current = std::filesystem::absolute(start, error);
    if (error) {
        current = start;
    }
    if (std::filesystem::is_regular_file(current)) {
        current = current.parent_path();
    }
    while (!current.empty()) {
        const std::filesystem::path candidate = current / relative;
        if (std::filesystem::is_regular_file(candidate)) {
            return candidate;
        }
        const std::filesystem::path parent = current.parent_path();
        if (parent == current) {
            break;
        }
        current = parent;
    }
    return {};
}

void ModuleLoader::collectTypeNames(const std::vector<Token>& tokens, std::vector<std::string>& names) {
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
        const bool typeDeclaration = tokens[i].text == "class" || tokens[i].text == "struct" || tokens[i].text == "enum";
        if (typeDeclaration && tokens[i + 1].type == Identifier) {
            names.push_back(tokens[i + 1].text);
        }
    }
}

void ModuleLoader::markNoStd(ASTNode& node, bool noStd) {
    node.noStd = noStd;
    if (node.receiver) {
        markNoStd(*node.receiver, noStd);
    }
    for (auto& child : node.children) {
        markNoStd(*child, noStd);
    }
}

bool ModuleLoader::declarationOnly(const ASTNode& module) {
    for (const auto& child : module.children) {
        switch (child->type) {
        case NodeType::ImportDeclaration:
        case NodeType::NamespaceDefinition:
        case NodeType::ClassDefinition:
        case NodeType::StructDefinition:
        case NodeType::EnumDefinition:
        case NodeType::FunctionDefinition:
        case NodeType::VariableDeclaration:
        case NodeType::AccessRule:
            break;
        default:
            return false;
        }
    }
    return true;
}

} // namespace c4r
