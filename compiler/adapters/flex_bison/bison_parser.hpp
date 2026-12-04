#pragma once

#include "../../ports/parser.hpp"

namespace facio::compiler::adapters {

class BisonParser {
public:
    [[nodiscard]] static ports::ParseResult parse(const domain::TokenSequence& tokens) noexcept;
};

} // namespace facio::compiler::adapters
