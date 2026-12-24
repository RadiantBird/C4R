#pragma once

#include <string>
#include <string_view>

namespace c4r {

class PreProcessor {
public:
    std::string process(std::string_view source, std::string sourcePath) const;
};

} // namespace c4r
