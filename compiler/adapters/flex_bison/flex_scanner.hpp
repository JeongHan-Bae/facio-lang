#pragma once

#include "../../ports/scanner.hpp"

namespace facio::compiler::adapters {

class FlexScanner {
public:
    [[nodiscard]] static ports::ScanResult scan(std::string_view source) noexcept;
};

} // namespace facio::compiler::adapters
