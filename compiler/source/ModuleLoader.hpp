#pragma once

#include "AST.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace c4r {

struct Compilation {
    std::vector<std::unique_ptr<ASTNode>> modules;
    std::size_t entry = 0;
};

class ModuleLoader {
public:
    explicit ModuleLoader(std::filesystem::path compilerPath = {});
    Compilation load(const std::filesystem::path& sourcePath);

private:
    struct SourceFile {
        std::filesystem::path path;
        std::vector<Token> tokens;
        std::vector<std::string> imports;
        bool noStd = false;
    };

    std::filesystem::path compilerPath_;
    std::vector<SourceFile> files_;
    std::unordered_set<std::string> visited_;
    std::vector<std::string> typeNames_;

    void discover(const std::filesystem::path& path);
    std::unique_ptr<ASTNode> parseFile(const SourceFile& file) const;
    std::filesystem::path resolveImport(const std::string& importName,
                                        const std::filesystem::path& importer) const;
    std::filesystem::path standardLibrary() const;
    static std::string readSource(const std::filesystem::path& path);
    static std::filesystem::path canonicalPath(const std::filesystem::path& path);
    static std::filesystem::path searchAncestors(const std::filesystem::path& start,
                                                 const std::filesystem::path& relative);
    static void collectTypeNames(const std::vector<Token>& tokens, std::vector<std::string>& names);
    static bool declarationOnly(const ASTNode& module);
    static void markNoStd(ASTNode& node, bool noStd);
};

} // namespace c4r
