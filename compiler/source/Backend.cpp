#include "Backend.hpp"

#include <cstdlib>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace c4r {

namespace {

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(std::filesystem::path path) : path_(std::move(path)) {}
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    TemporaryDirectory(TemporaryDirectory&& other) noexcept : path_(std::move(other.path_)) {
        other.path_.clear();
    }
    TemporaryDirectory& operator=(TemporaryDirectory&&) = delete;
    ~TemporaryDirectory() {
        std::error_code ignored;
        if (!path_.empty()) {
            std::filesystem::remove_all(path_, ignored);
        }
    }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::filesystem::path environmentPath(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return {};
    }
    return value;
}

std::string quoteArgument(const std::string& argument) {
#ifdef _WIN32
    std::string result = "\"";
    std::size_t slashes = 0;
    for (char character : argument) {
        if (character == '\\') {
            ++slashes;
            continue;
        }
        if (character == '"') {
            result.append(slashes * 2 + 1, '\\');
            result.push_back('"');
        }
        else {
            result.append(slashes, '\\');
            result.push_back(character);
        }
        slashes = 0;
    }
    result.append(slashes * 2, '\\');
    result.push_back('"');
    return result;
#else
    std::string result = "'";
    for (char character : argument) {
        if (character == '\'') {
            result += "'\\''";
        }
        else {
            result.push_back(character);
        }
    }
    result.push_back('\'');
    return result;
#endif
}

TemporaryDirectory makeTemporaryDirectory(const std::filesystem::path& parent) {
    std::random_device source;
    for (unsigned int attempt = 0; attempt < 1000; ++attempt) {
        const auto suffix = std::to_string(source()) + "-" + std::to_string(attempt);
        const auto candidate = parent / (".c4r-build-" + suffix);
        std::error_code error;
        if (std::filesystem::create_directory(candidate, error)) {
            return TemporaryDirectory(candidate);
        }
        if (error && error != std::errc::file_exists) {
            throw std::system_error(error, "Could not create temporary build directory");
        }
    }
    throw std::runtime_error("Could not create temporary build directory");
}

int runClang(const std::filesystem::path& clang, const std::filesystem::path& ir,
             const std::filesystem::path& runtime, const std::filesystem::path& executable) {
    std::string command = quoteArgument(clang.string()) + " " + quoteArgument(ir.string()) + " " +
        quoteArgument(runtime.string()) + " -fuse-ld=lld -o " + quoteArgument(executable.string());
#ifdef _WIN32
    command = "\"" + command + "\"";
#endif
    return std::system(command.c_str());
}

std::filesystem::path clangFileName() {
#ifdef _WIN32
    return "clang.exe";
#else
    return "clang";
#endif
}

} // namespace

Backend::Backend(std::filesystem::path compilerPath) : compilerPath_(std::move(compilerPath)) {}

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

    const auto clang = clangPath();
    if (!std::filesystem::is_regular_file(clang)) {
        throw std::runtime_error("Clang was not found. Set C4R_CLANG to its executable path.");
    }
    const auto runtime = runtimePath();
    if (!std::filesystem::is_regular_file(runtime)) {
        throw std::runtime_error("C4R runtime was not found. Set C4R_RUNTIME to its source path.");
    }

    const auto absoluteIR = std::filesystem::absolute(irPath);
    const auto absoluteExecutable = std::filesystem::absolute(executablePath);
    std::filesystem::path outputDirectory = absoluteExecutable.parent_path();
    if (outputDirectory.empty()) {
        outputDirectory = std::filesystem::current_path();
    }
    auto temporary = makeTemporaryDirectory(outputDirectory);
    const auto temporaryExecutable = temporary.path() / absoluteExecutable.filename();
    const int result = runClang(clang, absoluteIR, runtime, temporaryExecutable);
    if (result == -1) {
        throw std::runtime_error("Could not start Clang");
    }
    if (result != 0) {
        throw std::runtime_error("Clang failed with exit status " + std::to_string(result));
    }
    if (!std::filesystem::is_regular_file(temporaryExecutable) || std::filesystem::file_size(temporaryExecutable) == 0) {
        throw std::runtime_error("Clang did not produce an executable");
    }

    std::error_code error;
    std::filesystem::remove(absoluteExecutable, error);
    if (error) {
        throw std::system_error(error, "Could not replace output executable");
    }
    std::filesystem::rename(temporaryExecutable, absoluteExecutable, error);
    if (error) {
        throw std::system_error(error, "Could not install executable");
    }
}

std::filesystem::path Backend::clangPath() const {
    const auto configured = environmentPath("C4R_CLANG");
    if (!configured.empty()) {
        return configured;
    }
    const std::filesystem::path relative = std::filesystem::path("toolchain") / "llvm" / "bin" / clangFileName();
    if (!compilerPath_.empty()) {
        const auto found = searchAncestors(compilerPath_, relative);
        if (!found.empty()) {
            return found;
        }
    }
    return searchAncestors(std::filesystem::current_path(), relative);
}

std::filesystem::path Backend::runtimePath() const {
    const auto configured = environmentPath("C4R_RUNTIME");
    if (!configured.empty()) {
        return configured;
    }
    const std::filesystem::path relative = std::filesystem::path("compiler") / "runtime" / "C4RRuntime.c";
    if (!compilerPath_.empty()) {
        const auto found = searchAncestors(compilerPath_, relative);
        if (!found.empty()) {
            return found;
        }
    }
    return searchAncestors(std::filesystem::current_path(), relative);
}

std::filesystem::path Backend::searchAncestors(const std::filesystem::path& start,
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

bool Backend::sameFile(const std::filesystem::path& first, const std::filesystem::path& second) {
    std::error_code error;
    if (std::filesystem::equivalent(first, second, error) && !error) {
        return true;
    }
    error.clear();
    const auto left = std::filesystem::weakly_canonical(first, error);
    if (error) {
        return std::filesystem::absolute(first).lexically_normal() == std::filesystem::absolute(second).lexically_normal();
    }
    const auto right = std::filesystem::weakly_canonical(second, error);
    if (error) {
        return left == std::filesystem::absolute(second).lexically_normal();
    }
    return left == right;
}

} // namespace c4r
