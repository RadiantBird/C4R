#pragma once

#include <filesystem>
#include <optional>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace c4r {

class Backend {
public:
    void compile(const std::string& ir, const std::filesystem::path& irPath,
                 const std::filesystem::path& executablePath,
                 const std::optional<std::filesystem::path>& sourcePath = std::nullopt) const;

private:
    struct Handle {
        HANDLE value;
        ~Handle();
    };

    struct TemporaryFile {
        std::filesystem::path path;
        ~TemporaryFile();
    };

    static std::filesystem::path clangPath();

    static bool sameFile(const std::filesystem::path& first, const std::filesystem::path& second);

    static std::wstring quote(const std::wstring& argument);
};

} // namespace c4r
