#include "Backend.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace c4r {

void Backend::compile(const std::string& ir, const std::filesystem::path& irPath,
             const std::filesystem::path& executablePath,
             const std::optional<std::filesystem::path>& sourcePath) const {
    if (sameFile(irPath, executablePath) ||
        (sourcePath && (sameFile(*sourcePath, irPath) || sameFile(*sourcePath, executablePath)))) {
        throw std::invalid_argument("Input and output paths must not refer to the same file");
    }

    std::ofstream output(irPath, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("Could not create LLVM IR file");
    }
    output.write(ir.data(), static_cast<std::streamsize>(ir.size()));
    output.close();
    if (!output) {
        throw std::runtime_error("Could not write LLVM IR file");
    }

    const auto absoluteIR = std::filesystem::absolute(irPath);
    const auto absoluteExecutable = std::filesystem::absolute(executablePath);
    wchar_t tempName[MAX_PATH];
    if (!GetTempFileNameW(absoluteExecutable.parent_path().c_str(), L"c4r", 0, tempName)) {
        throw std::system_error(GetLastError(), std::system_category(), "Could not create temporary output file");
    }
    TemporaryFile temporary{std::filesystem::path(tempName)};
    if (!DeleteFileW(temporary.path.c_str())) {
        throw std::system_error(GetLastError(), std::system_category(), "Could not prepare temporary output file");
    }

    const auto clang = clangPath();
    if (!std::filesystem::is_regular_file(clang)) {
        throw std::runtime_error("Error: Clang was not found in the C4R toolchain.\nNote: Run setup.ps1 to install the required toolchain.");
    }
    std::wstring command = quote(clang.native()) + L" " + quote(absoluteIR.native()) + L" -fuse-ld=lld -o " + quote(temporary.path.native());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(clang.c_str(), command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
        throw std::system_error(GetLastError(), std::system_category(), "Could not start clang at " + clang.string());
    }
    Handle processHandle{process.hProcess};
    Handle threadHandle{process.hThread};
    if (WaitForSingleObject(processHandle.value, INFINITE) != WAIT_OBJECT_0) {
        throw std::system_error(GetLastError(), std::system_category(), "Could not wait for clang");
    }
    DWORD exitCode = 0;
    if (!GetExitCodeProcess(processHandle.value, &exitCode)) {
        throw std::system_error(GetLastError(), std::system_category(), "Could not read clang exit code");
    }
    if (exitCode != 0) {
        throw std::runtime_error("Clang failed with exit code " + std::to_string(exitCode));
    }
    if (!std::filesystem::is_regular_file(temporary.path) || std::filesystem::file_size(temporary.path) == 0) {
        throw std::runtime_error("Clang did not produce an executable");
    }
    if (!MoveFileExW(temporary.path.c_str(), absoluteExecutable.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        throw std::system_error(GetLastError(), std::system_category(), "Could not install executable");
    }
}

std::filesystem::path Backend::clangPath() {
    std::vector<wchar_t> buffer(512);
    DWORD length = 0;
    for (;;) {
        length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            throw std::system_error(GetLastError(), std::system_category(), "Could not locate C4R executable");
        }
        if (length < buffer.size()) {
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    auto root = std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
    for (int i = 0; i < 4; ++i) {
        root = root.parent_path();
    }
    return root / "toolchain" / "llvm" / "bin" / "clang.exe";
}

bool Backend::sameFile(const std::filesystem::path& first, const std::filesystem::path& second) {
    std::error_code error;
    bool equivalent = std::filesystem::equivalent(first, second, error);
    if (!error && equivalent) {
        return true;
    }
    const auto left = std::filesystem::weakly_canonical(first).native();
    const auto right = std::filesystem::weakly_canonical(second).native();
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring Backend::quote(const std::wstring& argument) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (wchar_t character : argument) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        if (character == L'"') {
            result.append(slashes * 2 + 1, L'\\');
        }
        else {
            result.append(slashes, L'\\');
        }
        slashes = 0;
        result += character;
    }
    result.append(slashes * 2, L'\\');
    result += L'"';
    return result;
}

Backend::Handle::~Handle() { CloseHandle(value); }

Backend::TemporaryFile::~TemporaryFile() {
std::error_code ignored;
std::filesystem::remove(path, ignored);
}

} // namespace c4r
