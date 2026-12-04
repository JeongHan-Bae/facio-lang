#pragma once

#include <facio/compiler/language.hpp>
#include "../../../domain/mid_ir/program.hpp"

#include <string_view>

namespace facio::compiler {

using CompileResult = CompileOutcome<domain::mid_ir::Program>;

// Compile FacIO source to optimized, materialized, target-independent Mid IR.
[[nodiscard]] CompileResult compile(std::string_view source,
                                    CompileOptions options = {}) noexcept;

} // namespace facio::compiler
