#pragma once

#include "../machine_contract.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace facio::compiler::backends::subleq_target::symbolic {

// Code and data addresses are resolved only after the complete instruction
// stream has been emitted. An instruction_cell reference is used when code
// deliberately patches a later A, B or C operand.
enum class ReferenceKind : std::uint8_t { literal, code, instruction_cell, data };
struct WordReference {
    ReferenceKind kind = ReferenceKind::literal;
    Cell literal = 0;
    std::uint32_t index = 0;
    std::uint8_t component = 0;
};
struct Triple {
    WordReference a;
    WordReference b;
    WordReference c;
};
struct SymbolicExport {
    std::string name;
    std::uint32_t first_data_cell = 0;
    std::uint32_t length = 0;
    std::string access;
};
struct DataRelocation {
    std::uint32_t cell = 0;
    WordReference address;
};
struct SymbolicSourceProcedure {
    std::uint32_t entry_instruction;
    std::uint32_t return_data_cell;
    std::optional<std::uint32_t> source_id;
    std::string source_name;
};
struct SymbolicSourceCall {
    std::uint32_t continuation_instruction;
    std::uint32_t caller_owner;
    std::uint32_t callee_owner;
    std::uint32_t source_site_id;
};
struct SymbolicProgram {
    std::vector<Triple> instructions;
    std::vector<Cell> data;
    std::vector<DataRelocation> data_relocations;
    std::vector<SymbolicExport> exports;
    std::vector<SourceSite> source_sites;
    std::optional<DiagnosticDescriptor> diagnostic_data_cells;
    std::vector<SymbolicSourceProcedure> source_procedures;
    std::vector<SymbolicSourceCall> source_calls;
    std::uint32_t entry_instruction = 0;
};

} // namespace facio::compiler::backends::subleq_target::symbolic
