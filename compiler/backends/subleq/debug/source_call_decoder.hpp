#pragma once

#include <subleq/machine.hpp>
#include <jh/meta>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace facio::compiler::backends::subleq_target {

enum class SourceCallDecodeError : std::uint8_t {
    missing_metadata, invalid_metadata, invalid_memory, unknown_continuation,
    cyclic_path, out_of_memory, internal_error,
};

struct SourceCallFrame {
    std::optional<std::uint32_t> source_procedure;
    std::string source_name;
    subleq::SourceSite call_origin;
};

class SourceCallDecoder {
public:
    using Result = jh::meta::expected<std::vector<SourceCallFrame>,
                                      SourceCallDecodeError>;
    [[nodiscard]] static Result decode(const subleq::ProgramImage& image,
                                       std::span<const std::uint32_t> memory,
                                       subleq::Address fault_pc) noexcept;
};

} // namespace facio::compiler::backends::subleq_target
