#pragma once

#include <jh/pod>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace subleq {

using Cell = std::int32_t;
using Address = std::int32_t;

inline constexpr std::uint32_t format_version = 1;
inline constexpr std::uint32_t abi_version = 1;
inline constexpr std::uint32_t cell_bits = 32;
#ifndef SUBLEQ_MAX_MEMORY_CELLS
#define SUBLEQ_MAX_MEMORY_CELLS 393216
#endif
#ifndef SUBLEQ_MAX_EXPORT_BINDINGS
#define SUBLEQ_MAX_EXPORT_BINDINGS 4096
#endif
#ifndef SUBLEQ_MAX_SOURCE_SITES
#define SUBLEQ_MAX_SOURCE_SITES 131072
#endif
#ifndef SUBLEQ_MAX_INSTRUCTION_BUDGET
#define SUBLEQ_MAX_INSTRUCTION_BUDGET 1000000
#endif
#ifndef SUBLEQ_MAX_IMPORT_BUFFER_BYTES
#define SUBLEQ_MAX_IMPORT_BUFFER_BYTES 16777216
#endif

static_assert(SUBLEQ_MAX_MEMORY_CELLS >= 3 && SUBLEQ_MAX_MEMORY_CELLS <= 2147483647);
static_assert(SUBLEQ_MAX_EXPORT_BINDINGS > 0 && SUBLEQ_MAX_EXPORT_BINDINGS < 4294967295ULL);
static_assert(SUBLEQ_MAX_SOURCE_SITES > 0 && SUBLEQ_MAX_SOURCE_SITES < 4294967295ULL);
static_assert(SUBLEQ_MAX_INSTRUCTION_BUDGET > 0 &&
              SUBLEQ_MAX_INSTRUCTION_BUDGET < 4294967295ULL);
static_assert(SUBLEQ_MAX_IMPORT_BUFFER_BYTES >= 4 &&
              SUBLEQ_MAX_IMPORT_BUFFER_BYTES <= 4294967295ULL);

inline constexpr std::uint32_t max_memory_cells = SUBLEQ_MAX_MEMORY_CELLS;
inline constexpr std::uint32_t max_export_bindings = SUBLEQ_MAX_EXPORT_BINDINGS;
inline constexpr std::uint32_t max_source_sites = SUBLEQ_MAX_SOURCE_SITES;
inline constexpr std::uint32_t max_instruction_budget = SUBLEQ_MAX_INSTRUCTION_BUDGET;
inline constexpr std::uint32_t max_import_buffer_bytes = SUBLEQ_MAX_IMPORT_BUFFER_BYTES;

enum class ControlTarget : Address {
    halt = -1,
    yield = -2,
    wait_input = -3,
    present = -4,
    breakpoint = -5,
    output_event = -6,
    program_trap = -7,
};

enum class LanguageTrapReason : Cell {
    explicit_trap = 1,
    array_bounds = 2,
    target_overlap = 3,
    division_by_zero = 4,
};

struct ExportDescriptor {
    std::string name;
    std::uint32_t address;
    std::uint32_t length;
    std::string type;
    std::string access;
};

struct SourceSite {
    std::uint32_t begin;
    std::uint32_t end;
    bool operator==(const SourceSite&) const = default;
};
static_assert(jh::pod::pod_like<SourceSite>);

struct DiagnosticDescriptor {
    std::uint32_t reason_address;
    std::uint32_t site_address;
};

struct SourceProcedureDescriptor {
    std::uint32_t entry_point;
    std::uint32_t return_address_cell;
    std::optional<std::uint32_t> source_id;
    std::string source_name;
};

struct SourceCallDescriptor {
    std::uint32_t continuation_point;
    std::uint32_t caller_owner;
    std::uint32_t callee_owner;
    std::uint32_t source_site_id;
};

struct SourceCallMetadata {
    std::vector<SourceProcedureDescriptor> procedures;
    std::vector<SourceCallDescriptor> calls;
};

struct ProgramImage {
    std::uint32_t format = format_version;
    std::uint32_t abi = abi_version;
    std::uint32_t memory_cells = 0;
    std::uint32_t entry_point = 0;
    std::vector<Cell> image;
    std::vector<ExportDescriptor> exports;
    std::vector<SourceSite> source_sites;
    std::optional<DiagnosticDescriptor> diagnostic;
    std::optional<SourceCallMetadata> source_calls;
};

} // namespace subleq
