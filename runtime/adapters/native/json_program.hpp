#pragma once

#include <subleq/machine.hpp>

#include <istream>

namespace subleq::runtime::adapters {

// Native JSON adapter boundary. Invalid JSON/fields throw to the caller's CLI
// or test boundary; the shared machine contract remains JSON-free.
[[nodiscard]] ProgramImage read_program(std::istream& input);

} // namespace subleq::runtime::adapters

#include "json_program_impl.hpp"
