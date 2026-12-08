#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include "backends/subleq/lowering/op_lowering.hpp"
#include "backends/subleq/lowering/op_verifier.hpp"
#include <subleq/runtime/machine.hpp>

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace m = facio::compiler::domain::mid_ir;
namespace h = facio::compiler::domain::typed_ir;
namespace o = facio::compiler::backends::subleq_target::op_ir;
namespace backend = facio::compiler::backends::subleq_target;

std::optional<m::Program> check_source(std::string_view source) {
    auto result = facio::compiler::compile(source);
    if (!result) return std::nullopt;
    auto program = std::move(*result);
    const auto instruction = std::ranges::find_if(program.code, [](const m::Instruction& item) {
        return item.op == m::Op::execute_assignment;
    });
    if (instruction == program.code.end()) return std::nullopt;
    const auto& statement = program.typed.statements[instruction->operand];
    m::PlaceCheck check{};
    check.places = statement.evaluation.locate_targets_first;
    for (const auto place : check.places)
        check.origins.push_back(program.typed.places[place].source);
    program.place_checks.push_back(std::move(check));
    instruction->op = m::Op::check_places;
    instruction->operand = static_cast<std::uint32_t>(program.place_checks.size() - 1);
    return program;
}

std::optional<std::uint32_t> export_address(const subleq::ProgramImage& image,
                                             std::string_view name) {
    for (const auto& item : image.exports)
        if (item.name == name) return item.address;
    return std::nullopt;
}

std::optional<subleq::Cell> trap_reason(const subleq::ProgramImage& image,
                                       const subleq::runtime::Machine& machine) {
    if (!image.diagnostic) return std::nullopt;
    return machine.memory()[image.diagnostic->reason_address];
}

std::optional<subleq::SourceSite> trap_site(const subleq::ProgramImage& image,
                                           const subleq::runtime::Machine& machine) {
    if (!image.diagnostic) return std::nullopt;
    const auto site = machine.memory()[image.diagnostic->site_address];
    if (site < 0 || static_cast<std::size_t>(site) >= image.source_sites.size())
        return std::nullopt;
    return image.source_sites[static_cast<std::size_t>(site)];
}

void singleton_check_lowers_without_commit() {
    auto program = check_source(
        "input int index; output int slots[2]; slots[index] = 7; present();");
    tt::expect(program.has_value(), "real source reaches the public check operation");
    if (!program) return;
    const auto place = program->place_checks.front().places.front();
    const auto expected_site = std::get<h::IndexStep>(program->typed.places[place].steps.front()).source;
    auto operation = backend::OpLowering::lower(*program);
    tt::expect(operation.has_value(), "SUBLEQ backend lowers the public check");
    if (!operation) return;
    const auto verified = backend::OpVerifier::verify(*operation);
    tt::expect(verified && std::ranges::none_of(operation->operations,
               [](const o::Operation& item) { return std::holds_alternative<o::Commit>(item.node); }),
               "standalone check has a valid OP region without destination commit");
    auto image = backend::Pipeline{}.generate(*program);
    tt::expect(image.has_value(), "same Mid IR reaches a real Program Image");
    if (!image) return;
    const auto index = export_address(*image, "index");
    const auto slots = export_address(*image, "slots");
    if (!index || !slots) { tt::expect(false, "image retains host bindings"); return; }
    image->image[*index] = 2;
    subleq::runtime::Machine invalid;
    if (!invalid.load(*image)) { tt::expect(false, "invalid-index image loads"); return; }
    const auto failed = invalid.run(1'000'000);
    tt::expect(!failed && failed.error() == subleq::runtime::MachineError::program_trap &&
               trap_reason(*image, invalid) == static_cast<subleq::Cell>(subleq::LanguageTrapReason::array_bounds) &&
               invalid.memory()[*slots] == 0 && !invalid.published_frame(),
               "array bounds traps before publication without writing the output");
    const auto site = trap_site(*image, invalid);
    tt::expect(site && site->begin == expected_site.begin && site->end == expected_site.end,
               "machine trap site points to the checked caller index");

    image->image[*index] = 0;
    subleq::runtime::Machine valid;
    if (!valid.load(*image)) { tt::expect(false, "valid-index image loads"); return; }
    const auto published = valid.run(1'000'000);
    tt::expect(published && published->status == subleq::runtime::Status::frame_ready &&
               valid.memory()[*slots] == 0 && valid.memory()[*slots + 1] == 0,
               "successful check reaches PRESENT with both old target cells unchanged");
}

void group_check_preserves_overlap_reason() {
    auto program = check_source(
        "struct Indices { int i; int j; }; input Indices indices; "
        "output int slots[2]; "
        "(slots[indices.i], slots[indices.j]) = (1, 2); present();");
    if (!program) { tt::expect(false, "group source reaches Mid IR"); return; }
    auto image = backend::Pipeline{}.generate(*program);
    tt::expect(image.has_value(), "group check reaches SUBLEQ image");
    if (!image) return;
    const auto indices = export_address(*image, "indices");
    const auto slots = export_address(*image, "slots");
    if (!indices || !slots) { tt::expect(false, "group image retains host bindings"); return; }
    image->image[*indices] = 0;
    image->image[*indices + 1] = 0;
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "overlap image loads"); return; }
    const auto failed = machine.run(1'000'000);
    tt::expect(!failed && failed.error() == subleq::runtime::MachineError::program_trap &&
               trap_reason(*image, machine) == static_cast<subleq::Cell>(subleq::LanguageTrapReason::target_overlap) &&
               machine.memory()[*slots] == 0 && !machine.published_frame(),
               "overlap keeps its distinct trap reason and commits no output");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"SUBLEQ singleton place check"> :
    jh::test::tiny_test::test_definition<"SUBLEQ singleton place check",
        &tests::singleton_check_lowers_without_commit> {};
template<> struct jh::test::tiny_test::test<"SUBLEQ group place check"> :
    jh::test::tiny_test::test_definition<"SUBLEQ group place check",
        &tests::group_check_preserves_overlap_reason> {};
template<> struct jh::test::tiny_test::session<"SUBLEQ place checks"> :
    jh::test::tiny_test::session_definition<"SUBLEQ place checks",
        jh::test::tiny_test::test<"SUBLEQ singleton place check">,
        jh::test::tiny_test::test<"SUBLEQ group place check">> {};
namespace tests { [[maybe_unused]] const tt::session<"SUBLEQ place checks"> registered{}; }
