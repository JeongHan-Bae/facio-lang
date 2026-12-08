#include <jh/test/cucumber/cucumber.hpp>

#include <facio/compiler/compiler.hpp>
#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace template_procedure_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::runtime::Status;

subleq::ProgramImage read_image() {
    std::ifstream input(TEMPLATE_PROCEDURE_IMAGE);
    if (!input) throw std::runtime_error("cannot open compiled template procedure image");
    return subleq::runtime::adapters::read_program(input);
}

struct Suite { subleq::ProgramImage image = read_image(); };

class Steps {
public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void load(cucumber::StepContext& context) {
        publications_ = 0;
        context.expect(bool(machine_.load(suite_.image)),
                       "Native runner loads the facioc Program Image");
    }
    void next(cucumber::StepContext& context) {
        for (std::size_t slice = 0; slice < 100'000; ++slice) {
            const auto result = machine_.run(100'000);
            if (!result) {
                context.expect(false, "Native runner returned an execution error");
                return;
            }
            if (result->status == Status::budget_exhausted) continue;
            last_ = result->status;
            if (last_ == Status::frame_ready) ++publications_;
            return;
        }
        context.expect(false, "Native runner exhausted the bounded BDD schedule");
    }
    void published(cucumber::StepContext& context) const {
        const auto frame = machine_.published_frame();
        context.expect(last_ == Status::frame_ready && frame && frame->size() == 1 &&
                       (*frame)[0].name == "results" &&
                       (*frame)[0].values == std::vector<subleq::Cell>{14, 21},
                       "two concrete template instances publish independent outputs");
    }
    void halted(cucumber::StepContext& context) const {
        context.expect(last_ == Status::halted && publications_ == 1 &&
                       !machine_.language_trap(),
                       "the image halts after one frame without a language trap");
    }

    void unknown_source(cucumber::StepContext&) {
        source_ = "template<int N> procedure bad(into int dst) { "
                  "dst = missing; } halt();";
    }
    void recursive_source(cucumber::StepContext&) {
        source_ = "template<int N> procedure f() { f<N + 1>(); } halt();";
    }
    void nested_record_source(cucumber::StepContext&) {
        source_ = "template<int N> requires (N > 0) struct Inner { int value; }; "
                  "template<int N> requires (true) struct Outer { Inner<N - 1> child; }; "
                  "Outer<1> object;";
    }
    void compile(cucumber::StepContext& context) {
        const auto result = facio::compiler::compile(source_);
        failure_ = result ? std::nullopt : std::optional{result.error()};
        context.expect(failure_.has_value(), "invalid candidate is rejected by the compiler");
    }
    void unknown(cucumber::StepContext& context) const {
        context.expect(failure_ && failure_->code == facio::compiler::CompileError::unknown_name &&
                       failure_->origin.begin == source_.find("missing"),
                       "unused candidate error retains the missing name location");
    }
    void cycle(cucumber::StepContext& context) const {
        context.expect(failure_ && failure_->code ==
                           facio::compiler::CompileError::cyclic_compile_time_dependency &&
                       !failure_->cycles.empty() &&
                       !failure_->cycles.front().steps.empty() &&
                       failure_->cycles.front().steps.front().from ==
                           failure_->cycles.front().steps.back().to,
                       "changing-key recursion reports a closed declaration dependency path");
    }
    void inner_no_match(cucumber::StepContext& context) const {
        context.expect(failure_ && failure_->code ==
                           facio::compiler::CompileError::template_no_match &&
                       failure_->origin.begin == source_.find("Inner<N - 1>"),
                       "the nested template use owns the missing-candidate diagnostic");
    }

private:
    Suite& suite_;
    subleq::runtime::Machine machine_;
    Status last_ = Status::unloaded;
    std::size_t publications_ = 0;
    std::string_view source_;
    std::optional<facio::compiler::CompileFailure> failure_;
};

using Definition = cucumber::StepDefinition<Steps,
    cucumber::Given<"the suite loads a facioc-generated procedure template image", &Steps::load>,
    cucumber::When<"the Native SUBLEQ runner reaches its first publication", &Steps::next>,
    cucumber::Then<"the frame contains first 14 and second 21", &Steps::published>,
    cucumber::When<"the Native SUBLEQ runner resumes", &Steps::next>,
    cucumber::Then<"it halts without a language trap or another frame", &Steps::halted>,
    cucumber::Given<"an unused template procedure reads a missing name", &Steps::unknown_source>,
    cucumber::Given<"a template procedure calls itself with a changed value key", &Steps::recursive_source>,
    cucumber::Given<"an outer template is accepted but its nested record has no candidate", &Steps::nested_record_source>,
    cucumber::When<"the compiler analyzes that candidate", &Steps::compile>,
    cucumber::Then<"it reports unknown_name at the missing name", &Steps::unknown>,
    cucumber::Then<"it reports a closed cyclic compile-time dependency", &Steps::cycle>,
    cucumber::Then<"it reports template_no_match at the inner record use", &Steps::inner_no_match>
>;
} // namespace template_procedure_bdd

int main() {
    try {
        template_procedure_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<template_procedure_bdd::Definition>(
            TEMPLATE_PROCEDURE_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "template procedure BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
