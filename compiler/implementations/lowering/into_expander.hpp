#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <cstdint>

namespace facio::compiler::implementations {

class IntoExpander {
public:
    using Result = CompileOutcome<domain::mid_ir::Program>;
    [[nodiscard]] static Result expand(domain::mid_ir::Program&& program,
                                       std::uint32_t max_expansions = 10'000) noexcept;
};

} // namespace facio::compiler::implementations
