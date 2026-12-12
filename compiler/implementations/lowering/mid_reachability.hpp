#pragma once

#include "../../domain/mid_ir/program.hpp"
#include <facio/compiler/language.hpp>

#include <jh/meta>

#include <cstdint>
#include <vector>

namespace facio::compiler::implementations {

struct MidReachabilityReport {
    std::vector<std::uint8_t> blocks;
    std::vector<std::uint8_t> instructions;
    std::vector<std::uint8_t> procedures;
};

class MidReachability {
public:
    using Result = jh::meta::expected<MidReachabilityReport, CompileError>;
    [[nodiscard]] static Result analyze(
        const domain::mid_ir::Program& program) noexcept;
};

} // namespace facio::compiler::implementations
