#pragma once

#include "../domain/mid_ir/program.hpp"
#include <facio/compiler/compiler.hpp>

namespace facio::compiler::application {

using LanguageResult = CompileResult;

[[nodiscard]] LanguageResult compile_language(std::string_view source,
                                              CompileOptions options) noexcept;

} // namespace facio::compiler::application
