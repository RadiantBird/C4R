#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace c4r {

class Backend {
public:
    explicit Backend(std::filesystem::path compilerPath = {});
    void compile(const std::string& ir, const std::filesystem::path& irPath,
                 const std::filesystem::path& executablePath,
                 const std::optional<std::filesystem::path>& sourcePath = std::nullopt) const;

private:
    std::filesystem::path compilerPath_;

    std::filesystem::path clangPath() const;
    std::filesystem::path runtimePath() const;
    static std::filesystem::path searchAncestors(const std::filesystem::path& start,
                                                 const std::filesystem::path& relative);
    static bool sameFile(const std::filesystem::path& first, const std::filesystem::path& second);
};

} // namespace c4r
