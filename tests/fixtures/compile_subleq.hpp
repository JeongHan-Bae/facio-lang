#pragma once

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"

#include <string_view>
#include <utility>

namespace subleq::tests::fixtures {

[[nodiscard]] inline facio::compiler::backends::subleq_target::Result
compile_subleq(std::string_view source, facio::compiler::CompileOptions options = {}) noexcept {
    auto language = facio::compiler::compile(source, options);
    if (!language) return language.error();
    auto image = facio::compiler::backends::subleq_target::Pipeline{}.generate(*language);
    if (!image) return facio::compiler::CompileFailure{image.error(), {}, {}};
    return std::move(*image);
}

} // namespace subleq::tests::fixtures
