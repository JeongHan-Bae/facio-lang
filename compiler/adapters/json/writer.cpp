#include "writer.hpp"

#include <nlohmann/json.hpp>

#include <new>

namespace facio::compiler::adapters {

jh::meta::expected<bool, NlohmannProgramImageWriter::Error>
NlohmannProgramImageWriter::write(const subleq::ProgramImage& program,
                                  std::ostream& output) noexcept {
    try {
        nlohmann::json exports = nlohmann::json::object();
        for (const auto& item : program.exports) {
            exports[item.name] = {
                {"address", item.address},
                {"length", item.length},
                {"type", item.type},
                {"access", item.access},
            };
        }
        nlohmann::json source_sites = nlohmann::json::array();
        for (const auto& site : program.source_sites)
            source_sites.push_back({{"begin", site.begin}, {"end", site.end}});
        nlohmann::json diagnostic = nullptr;
        if (program.diagnostic)
            diagnostic = {{"reason_address", program.diagnostic->reason_address},
                          {"site_address", program.diagnostic->site_address}};
        nlohmann::json source_calls = nullptr;
        if (program.source_calls) {
            nlohmann::json procedures = nlohmann::json::array();
            for (const auto& procedure : program.source_calls->procedures)
                procedures.push_back({
                    {"entry_point", procedure.entry_point},
                    {"return_address_cell", procedure.return_address_cell},
                    {"source_id", procedure.source_id
                        ? nlohmann::json(*procedure.source_id) : nlohmann::json(nullptr)},
                    {"source_name", procedure.source_name},
                });
            nlohmann::json calls = nlohmann::json::array();
            for (const auto& call : program.source_calls->calls)
                calls.push_back({
                    {"continuation_point", call.continuation_point},
                    {"caller_owner", call.caller_owner},
                    {"callee_owner", call.callee_owner},
                    {"source_site_id", call.source_site_id},
                });
            source_calls = {{"procedures", procedures}, {"calls", calls}};
        }
        const nlohmann::json document = {
            {"format", "subleq-program"},
            {"version", program.format},
            {"abi", program.abi},
            {"machine", {{"cell_bits", subleq::cell_bits},
                         {"memory_cells", program.memory_cells},
                         {"entry_point", program.entry_point}}},
            {"image", program.image},
            {"exports", exports},
            {"source_sites", source_sites},
            {"diagnostic", diagnostic},
            {"source_calls", source_calls},
        };
        const auto encoded = document.dump(2) + '\n';
        try {
            output << encoded;
            if (!output) return jh::meta::unexpected{Error::io_error};
            return true;
        } catch (...) {
            return jh::meta::unexpected{Error::io_error};
        }
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{Error::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{Error::internal_error};
    }
}

} // namespace facio::compiler::adapters
