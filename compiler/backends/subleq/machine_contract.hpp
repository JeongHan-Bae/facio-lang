#pragma once

#include <subleq/machine.hpp>

namespace facio::compiler::backends::subleq_target {

using ::subleq::Cell;
using ::subleq::Address;
using ::subleq::ProgramImage;
using ::subleq::ControlTarget;
using ::subleq::SourceSite;
using ::subleq::DiagnosticDescriptor;
using ::subleq::ExportDescriptor;
using ::subleq::LanguageTrapReason;
using ::subleq::max_memory_cells;
using ::subleq::max_export_bindings;
using ::subleq::max_source_sites;

} // namespace facio::compiler::backends::subleq_target
