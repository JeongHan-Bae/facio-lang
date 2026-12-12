#pragma once

// Test fixture: load a compiler image and drive one Native SUBLEQ scenario.
#include <jh/test/cucumber/cucumber.hpp>
#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <fstream>
#include <optional>
#include <stdexcept>

namespace native_image_bdd {
namespace cucumber = jh::test::cucumber;

subleq::ProgramImage read_image(const char* path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open compiler-generated image");
    return subleq::runtime::adapters::read_program(input);
}

struct NativeScenario {
    subleq::runtime::Machine machine;
    bool published = false;
    bool halted = false;
    std::optional<subleq::runtime::MachineError> error;

    void load(const subleq::ProgramImage& image, cucumber::StepContext& context) {
        published = false;
        halted = false;
        error.reset();
        context.expect(bool(machine.load(image)), "Native runner loads the facioc JSON image");
    }

    void drive(cucumber::StepContext& context) {
        for (std::size_t turn = 0; turn < 1'000'000; ++turn) {
            const auto result = machine.run(100'000);
            if (!result) { error = result.error(); return; }
            if (result->status == subleq::runtime::Status::budget_exhausted) continue;
            if (result->status == subleq::runtime::Status::frame_ready) {
                published = true;
                continue;
            }
            halted = result->status == subleq::runtime::Status::halted;
            return;
        }
        context.expect(false, "runner exceeded the bounded call count");
    }
};
} // namespace native_image_bdd
