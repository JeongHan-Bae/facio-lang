#pragma once

#include "../artifact/program.hpp"

namespace facio::compiler::backends::gnu89_target {

class Codegen {
public:
    using Artifact = gnu89_target::Artifact;
    using Error = CompileError;

    [[nodiscard]] static jh::meta::expected<Artifact, Error>
    generate(const domain::mid_ir::Program& program,
             FrameLayout layout) noexcept;
};

} // namespace facio::compiler::backends::gnu89_target
