#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>
#include <facio/compiler/compiler.hpp>
#include "ports/artifact_writer.hpp"
#include "ports/target.hpp"

#include <cstdint>
#include <sstream>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace mid = facio::compiler::domain::mid_ir;

enum class MockError { rejected };
struct ProcedureCountArtifact { std::uint32_t procedures; };

struct ProcedureCountBackend {
    using Artifact = ProcedureCountArtifact;
    using Error = MockError;

    jh::meta::expected<Artifact, Error> generate(const mid::Program& program) noexcept {
        const auto count = static_cast<std::uint32_t>(program.typed.procedures.size());
        if (count != 2) return jh::meta::unexpected{Error::rejected};
        return Artifact{count};
    }
};

enum class MockWriteError { io_error };
struct ProcedureCountWriter {
    using Error = MockWriteError;

    jh::meta::expected<bool, Error> write(const ProcedureCountArtifact& artifact,
                                          std::ostream& output) noexcept {
        try {
            output << artifact.procedures;
            if (!output) return jh::meta::unexpected{Error::io_error};
            return true;
        } catch (...) {
            return jh::meta::unexpected{Error::io_error};
        }
    }
};

void target_port_output_and_error_are_independent() {
    facio::compiler::ports::TargetBackend auto backend = ProcedureCountBackend{};
    auto language = facio::compiler::compile(
        "procedure First() { } procedure Second() { } First(); Second();");
    tt::expect(language.has_value(), "real FacIO source reaches target-independent Mid IR");
    if (!language) return;
    auto artifact = backend.generate(*language);
    tt::expect(artifact && artifact->procedures == 2,
               "a direct target produces its own procedure-count artifact");
    if (artifact) {
        facio::compiler::ports::ArtifactWriter<ProcedureCountArtifact> auto writer =
            ProcedureCountWriter{};
        std::ostringstream output;
        auto written = writer.write(*artifact, output);
        tt::expect(written && output.str() == "2",
                   "the target artifact uses its own ostream writer Port");
    }
    auto no_procedures = facio::compiler::compile("halt();");
    tt::expect(no_procedures.has_value(), "second real source reaches the same Mid IR Port");
    if (!no_procedures) return;
    auto failure = backend.generate(*no_procedures);
    tt::expect(!failure && failure.error() == MockError::rejected,
               "a direct target owns its enum error contract");
}

void target_writer_reports_stream_failure() {
    facio::compiler::ports::ArtifactWriter<ProcedureCountArtifact> auto writer =
        ProcedureCountWriter{};
    std::ostringstream output;
    output.setstate(std::ios::badbit);
    const auto written = writer.write(ProcedureCountArtifact{2}, output);
    tt::expect(!written && written.error() == MockWriteError::io_error,
               "the ostream writer reports output failure as its own error");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"target port composition"> :
    jh::test::tiny_test::test_definition<"target port composition",
        &tests::target_port_output_and_error_are_independent> {};
template<> struct jh::test::tiny_test::test<"target writer failure"> :
    jh::test::tiny_test::test_definition<"target writer failure",
        &tests::target_writer_reports_stream_failure> {};
template<> struct jh::test::tiny_test::session<"target port unit"> :
    jh::test::tiny_test::session_definition<"target port unit",
        jh::test::tiny_test::test<"target port composition">,
        jh::test::tiny_test::test<"target writer failure">> {};
namespace tests { [[maybe_unused]] const tt::session<"target port unit"> registered{}; }
