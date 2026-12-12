#pragma once

#include "../artifact/program.hpp"

#include <jh/meta>

#include <cstdint>
#include <ostream>

namespace facio::compiler::backends::gnu89_target {

enum class WriterError : std::uint8_t { io_error, out_of_memory, internal_error };

class OstreamWriter {
public:
    using Error = WriterError;
    [[nodiscard]] static jh::meta::expected<bool, Error>
    write(const Artifact& artifact, std::ostream& output) noexcept;
};

} // namespace facio::compiler::backends::gnu89_target
