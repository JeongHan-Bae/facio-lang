#pragma once

#include "codegen/c_codegen.hpp"
#include "lowering/frame_layout.hpp"
#include "writer/ostream_writer.hpp"

#include <cstdint>
#include <limits>
#include <utility>

namespace facio::compiler::backends::gnu89_target {

using Writer = OstreamWriter;

struct Pipeline {
    using Artifact = gnu89_target::Artifact;
    using Error = CompileError;

    std::uint64_t max_object_cells = std::numeric_limits<std::uint32_t>::max();
    std::uint64_t max_state_cells = std::numeric_limits<std::uint32_t>::max();

    [[nodiscard]] jh::meta::expected<Artifact, Error>
    generate(const domain::mid_ir::Program& program) const noexcept {
        auto layout = StaticFrameLayout::plan(
            program, max_object_cells, max_state_cells);
        if (!layout) return jh::meta::unexpected{layout.error()};
        return facio::compiler::backends::gnu89_target::Codegen::generate(program, std::move(*layout));
    }
};

} // namespace facio::compiler::backends::gnu89_target
