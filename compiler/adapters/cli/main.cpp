#include <facio/compiler/compiler.hpp>
#include "../../backends/subleq/pipeline.hpp"
#include "../json/writer.hpp"

#include <jh/meta>

#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
enum class Target { unsupported, subleq };

constexpr auto targets = jh::meta::make_lookup_map(
    std::array{std::pair{std::string_view{"subleq"}, Target::subleq}},
    Target::unsupported);

} // namespace

int main(int argc, char** argv) {
    if (argc != 6 || std::string_view(argv[1]) != "--target" ||
        std::string_view(argv[4]) != "-o") {
        std::cerr << "usage: facioc --target subleq <source.facio> -o <artifact>\n";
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
            auto written = facio::compiler::adapters::NlohmannProgramImageWriter::write(*image, output);
            if (!written) {
                std::cerr << "output error: " << static_cast<int>(written.error()) << '\n';
                return 1;
            }
            return 0;
        }
        case Target::unsupported:
            return 2;
        }
    } catch (const std::exception& ex) {
        std::cerr << "compile error: " << ex.what() << '\n';
        return 1;
    }
    return 2;
}
