#include <facio/compiler/compiler.hpp>
#include "../../ports/target.hpp"
#if defined(FACIO_ENABLE_SUBLEQ_BACKEND)
#include "../../backends/subleq/pipeline.hpp"
#endif
#if defined(FACIO_ENABLE_GNU89_BACKEND)
#include "../../backends/gnu89/pipeline.hpp"
#endif

#include <jh/meta>

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
enum class Target : std::uint8_t {
    unsupported = 0,
    subleq = 1,
    gnu89 = 2,
};

#if defined(FACIO_ENABLE_SUBLEQ_BACKEND)
constexpr auto subleq_target =
    std::pair{std::string_view{"subleq"}, Target::subleq};
#endif
#if defined(FACIO_ENABLE_GNU89_BACKEND)
constexpr auto gnu89_target =
    std::pair{std::string_view{"gnu89"}, Target::gnu89};
#endif
constexpr std::array<std::pair<std::string_view, Target>,
                     FACIO_ENABLED_BACKEND_COUNT> target_entries{{
#if defined(FACIO_ENABLE_SUBLEQ_BACKEND)
    subleq_target,
#endif
#if defined(FACIO_ENABLE_GNU89_BACKEND)
    gnu89_target,
#endif
}};
constexpr auto targets = jh::meta::make_lookup_map(
    target_entries,
    Target::unsupported);
#if defined(FACIO_ENABLE_SUBLEQ_BACKEND)
static_assert(targets["subleq"] == Target::subleq);
#else
static_assert(targets["subleq"] == Target::unsupported);
#endif
#if defined(FACIO_ENABLE_GNU89_BACKEND)
static_assert(targets["gnu89"] == Target::gnu89);
#else
static_assert(targets["gnu89"] == Target::unsupported);
#endif

} // namespace

int main(int argc, char** argv) {
    if (argc != 6 || std::string_view(argv[1]) != "--target" ||
        std::string_view(argv[4]) != "-o") {
        std::cerr << "usage: facioc --target <"
#if defined(FACIO_ENABLE_SUBLEQ_BACKEND)
                  << "subleq"
#endif
#if defined(FACIO_ENABLE_SUBLEQ_BACKEND) && defined(FACIO_ENABLE_GNU89_BACKEND)
                  << "|"
#endif
#if defined(FACIO_ENABLE_GNU89_BACKEND)
                  << "gnu89"
#endif
                  << "> <source.facio> -o <artifact>\n";
        return 2;
    }
    const auto target = targets[std::string_view(argv[2])];
    if (target == Target::unsupported) {
        std::cerr << "unsupported target: " << argv[2] << '\n';
        return 2;
    }
    try {
        std::ifstream input(argv[3]);
        if (!input) throw std::runtime_error("cannot open source file");
        const std::string source(std::istreambuf_iterator<char>{input}, {});
        if (input.bad()) throw std::runtime_error("cannot read source file");
        const auto result = facio::compiler::compile(source);
        if (!result) {
            const auto error = result.error();
            std::cerr << "compile error: " << facio::compiler::compile_error_name(error.code);
            if (error.origin.end > error.origin.begin)
                std::cerr << " at bytes " << error.origin.begin << ':' << error.origin.end;
            std::cerr << '\n';
            for (const auto& related : error.related_origins)
                std::cerr << "  related declaration at bytes " << related.begin << ':'
                          << related.end << '\n';
            for (const auto& cycle : error.cycles) {
                if (cycle.steps.empty()) continue;
                std::cerr << "  cycle: " << cycle.steps.front().from;
                for (const auto& step : cycle.steps) std::cerr << " -> " << step.to;
                std::cerr << '\n';
                for (const auto& step : cycle.steps)
                    std::cerr << "    " << step.from << " -> " << step.to
                              << " at bytes " << step.source.begin << ':'
                              << step.source.end << '\n';
            }
            return 1;
        }
        switch (target) {
#if defined(FACIO_ENABLE_GNU89_BACKEND)
        case Target::gnu89: {
            facio::compiler::ports::TargetBackend auto backend =
                facio::compiler::backends::gnu89_target::Pipeline{};
            auto artifact = backend.generate(*result);
            if (!artifact) {
                std::cerr << "backend error: "
                          << facio::compiler::compile_error_name(artifact.error()) << '\n';
                return 1;
            }
            std::ofstream output(argv[5]);
            if (!output) throw std::runtime_error("cannot open output file");
            auto written =
                    facio::compiler::backends::gnu89_target::Writer::write(*artifact, output);
            if (!written) {
                std::cerr << "output error: " << static_cast<int>(written.error()) << '\n';
                return 1;
            }
            return 0;
        }
#endif
#if defined(FACIO_ENABLE_SUBLEQ_BACKEND)
        case Target::subleq: {
            facio::compiler::ports::TargetBackend auto backend =
                facio::compiler::backends::subleq_target::Pipeline{};
            auto image = backend.generate(*result);
            if (!image) {
                std::cerr << "backend error: "
                          << facio::compiler::compile_error_name(image.error()) << '\n';
                return 1;
            }
            std::ofstream output(argv[5]);
            if (!output) throw std::runtime_error("cannot open output file");
            auto written =
                    facio::compiler::backends::subleq_target::Writer::write(*image, output);
            if (!written) {
                std::cerr << "output error: " << static_cast<int>(written.error()) << '\n';
                return 1;
            }
            return 0;
        }
#endif
        default:
            return 2;
        }
    } catch (const std::exception& ex) {
        std::cerr << "compile error: " << ex.what() << '\n';
        return 1;
    }
}
