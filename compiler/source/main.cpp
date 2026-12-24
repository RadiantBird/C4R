#include "Assembler.hpp"
#include "Backend.hpp"
#include "ModuleLoader.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

int main(int argc, char* argv[]) {
    try {
        std::filesystem::path inputPath;
        std::filesystem::path executablePath;
        for (int i = 1; i < argc; ++i) {
            std::string_view argument = argv[i];
            if (argument == "-o") {
                if (!executablePath.empty() || i + 1 >= argc || argv[i + 1][0] == '-' || argv[i + 1][0] == '\0') {
                    throw std::invalid_argument("Usage: c4r input.c4r [-o output.exe]");
                }
                executablePath = argv[++i];
            }
            else if (argument.empty() || argument.front() == '-' || !inputPath.empty()) {
                throw std::invalid_argument("Usage: c4r input.c4r [-o output.exe]");
            }
            else {
                inputPath = argument;
            }
        }
        if (inputPath.empty()) {
            throw std::invalid_argument("Usage: c4r input.c4r [-o output.exe]");
        }
        if (executablePath.empty()) {
            executablePath = inputPath;
            executablePath.replace_extension(".exe");
        }
        if (!std::filesystem::is_regular_file(inputPath)) {
            throw std::runtime_error("Input file does not exist or is not a regular file");
        }
        std::filesystem::path compilerPath;
        if (argc > 0) {
            compilerPath = argv[0];
        }
        c4r::ModuleLoader moduleLoader(compilerPath);
        auto compilation = moduleLoader.load(inputPath);
        std::vector<const c4r::ASTNode*> modules;
        modules.reserve(compilation.modules.size());
        for (const auto& module : compilation.modules) {
            modules.push_back(module.get());
        }
        c4r::Assembler assembler;
        struct TemporaryIR {
            std::filesystem::path directory;
            ~TemporaryIR() {
                std::error_code ignored;
                if (!directory.empty()) {
                    std::filesystem::remove(directory / "output.ll", ignored);
                    std::filesystem::remove(directory, ignored);
                }
            }
        } temporaryIR;
        const auto tempDirectory = std::filesystem::temp_directory_path();
        for (unsigned int i = 0; i < 10000; ++i) {
            auto candidate = tempDirectory / ("c4r-" + std::to_string(i));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                temporaryIR.directory = std::move(candidate);
                break;
            }
            if (error) {
                throw std::system_error(error, "Could not create temporary directory");
            }
        }
        if (temporaryIR.directory.empty()) {
            throw std::runtime_error("Could not create temporary directory");
        }
        c4r::Backend backend(compilerPath);
        backend.compile(assembler.assemble(*compilation.modules[compilation.entry], modules),
                        temporaryIR.directory / "output.ll", executablePath, inputPath);
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
