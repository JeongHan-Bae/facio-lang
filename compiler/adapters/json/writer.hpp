#pragma once

#include "../../ports/artifact_writer.hpp"
#include <subleq/machine.hpp>

#include <ostream>

namespace facio::compiler::adapters {

enum class ProgramImageWriteError { out_of_memory, io_error, internal_error };

class NlohmannProgramImageWriter {
public:
    using Error = ProgramImageWriteError;
    [[nodiscard]] static jh::meta::expected<bool, Error>
    write(const subleq::ProgramImage& program, std::ostream& output) noexcept;
};

} // namespace facio::compiler::adapters
