#include "ostream_writer.hpp"

#include <new>

namespace facio::compiler::backends::gnu89_target {

jh::meta::expected<bool, OstreamWriter::Error>
OstreamWriter::write(const Artifact& artifact, std::ostream& output) noexcept {
    try {
        output << artifact.source;
        if (!output) return jh::meta::unexpected{Error::io_error};
        return true;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{Error::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{Error::io_error};
    }
}

} // namespace facio::compiler::backends::gnu89_target
