#pragma once

#include "target_pipeline.hpp"
#include "lowering/op_lowering.hpp"
#include "lowering/op_verifier.hpp"
#include "codegen/op_machine_codegen.hpp"
#include "assembler/symbolic_assembler.hpp"

namespace facio::compiler::backends::subleq_target {

using Pipeline = TargetPipeline<OpLowering, OpVerifier,
    OpMachineCodegen, SymbolicAssembler>;
using Result = CompileOutcome<subleq::ProgramImage>;

} // namespace facio::compiler::backends::subleq_target
