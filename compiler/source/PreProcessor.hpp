#pragma once

#include <string>
#include <string_view>

namespace c4r {

struct PreprocessResult {
    std::string source;
    bool noStd = false;
};

class PreProcessor {
public:
    PreprocessResult process(std::string_view source, std::string sourcePath) const;
};

} // namespace c4r
