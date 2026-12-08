#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include <subleq/runtime/machine.hpp>

#include <algorithm>
#include <optional>
#include <ranges>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;
namespace backend = facio::compiler::backends::subleq_target;

void run_forward_declaration_image(std::string_view source,
                                   std::string_view output, subleq::Cell expected) {
    auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "forward-declaration source reaches public Mid IR");
    if (!middle) return;
    auto image = backend::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "same Mid IR reaches a real SUBLEQ image");
    if (!image) return;
    const auto binding = std::ranges::find_if(image->exports, [&](const auto& item) {
        return item.name == output;
    });
    if (binding == image->exports.end()) {
        tt::expect(false, "image exports the expected output");
        return;
    }
    subleq::runtime::Machine machine;
    tt::expect(bool(machine.load(*image)), "forward-declaration image loads in Native VM");
    const auto published = machine.run(subleq::max_instruction_budget);
    tt::expect(published && published->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[binding->address] == expected,
               "Native VM publishes the forward-bound value");
}

void forward_struct_and_callable_native() {
    run_forward_declaration_image(
        "procedure first() { second(); result = Later { value: 10 }; } "
        "output Later result; procedure second() { } "
        "struct Later { int value; }; first(); present();",
        "result", 10);
}

void forward_consteval_initializer_native() {
    run_forward_declaration_image(
        "int value = calculate(); output int result; "
        "consteval function int calculate() { return 7; } "
        "result = value; present();",
        "result", 7);
}

void forward_constant_dependency_native() {
    run_forward_declaration_image(
        "const int A = B + 1; output int result; const int B = 2; "
        "result = A; present();",
        "result", 3);
}

void forward_consteval_constant_chain_native() {
    run_forward_declaration_image(
        "const int A = B + 1; const int B = calculate(); output int result; "
        "consteval function int calculate() { return 2; } "
        "result = A; present();",
        "result", 3);
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"Native forward struct and callable"> :
    jh::test::tiny_test::test_definition<"Native forward struct and callable",
        &tests::forward_struct_and_callable_native> {};
template<> struct jh::test::tiny_test::test<"Native forward consteval initializer"> :
    jh::test::tiny_test::test_definition<"Native forward consteval initializer",
        &tests::forward_consteval_initializer_native> {};
template<> struct jh::test::tiny_test::test<"Native forward constant dependency"> :
    jh::test::tiny_test::test_definition<"Native forward constant dependency",
        &tests::forward_constant_dependency_native> {};
template<> struct jh::test::tiny_test::test<"Native forward consteval constant chain"> :
    jh::test::tiny_test::test_definition<"Native forward consteval constant chain",
        &tests::forward_consteval_constant_chain_native> {};
template<> struct jh::test::tiny_test::session<"Native declaration order"> :
    jh::test::tiny_test::session_definition<"Native declaration order",
        jh::test::tiny_test::test<"Native forward struct and callable">,
        jh::test::tiny_test::test<"Native forward consteval initializer">,
        jh::test::tiny_test::test<"Native forward constant dependency">,
        jh::test::tiny_test::test<"Native forward consteval constant chain">> {};
namespace tests { [[maybe_unused]] const tt::session<"Native declaration order"> registered{}; }
