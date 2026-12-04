#pragma once

#include "../../domain/mid_ir/program.hpp"
#include "../../ports/target.hpp"

#include <concepts>

namespace facio::compiler::backends::subleq_target {

template <class Lowering, class Verifier, class Codegen, class Assembler>
requires ports::TargetLowering<Lowering, domain::mid_ir::Program> &&
         ports::TargetVerifier<Verifier, typename Lowering::Output> &&
         ports::TargetCodegen<Codegen, typename Lowering::Output> &&
         ports::TargetAssembler<Assembler, typename Codegen::Output> &&
         std::same_as<typename Lowering::Error, typename Verifier::Error> &&
         std::same_as<typename Lowering::Error, typename Codegen::Error> &&
         std::same_as<typename Lowering::Error, typename Assembler::Error>
struct TargetPipeline {
    Lowering lowering;
    Verifier verifier;
    Codegen codegen;
    Assembler assembler;

    using Output = typename Assembler::Output;
    using Artifact [[maybe_unused]] = Output;
    using Error = typename Lowering::Error;

    [[nodiscard]] jh::meta::expected<Output, Error>
    generate(const domain::mid_ir::Program& middle) noexcept {
        auto operation = lowering.lower(middle);
        if (!operation) return jh::meta::unexpected{operation.error()};
        auto verified = verifier.verify(*operation);
        if (!verified) return jh::meta::unexpected{verified.error()};
        auto symbolic = codegen.generate(*operation);
        if (!symbolic) return jh::meta::unexpected{symbolic.error()};
        return assembler.assemble(*symbolic);
    }
};

} // namespace facio::compiler::backends::subleq_target
