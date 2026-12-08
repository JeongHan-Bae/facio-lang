#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <facio/compiler/compiler.hpp>
#include "backends/subleq/pipeline.hpp"
#include <subleq/runtime/machine.hpp>

#include <algorithm>
#include <optional>
#include <string_view>

namespace tests {
namespace tt = jh::test::tiny_test;

void canonical_record_instance_reaches_native_machine() {
    constexpr std::string_view source =
        "template<int N> struct Fixed { int raw; }; "
        "const int SCALE = 256; output int result; "
        "Fixed<SCALE> a = Fixed<128 + 128> { raw: 3 }; "
        "Fixed<256> b = Fixed<256> { raw: 7 }; "
        "result = a.raw + b.raw; present();";
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle), "same typed template value reaches public Mid IR");
    if (!middle) return;
    const auto image = facio::compiler::backends::subleq_target::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "concrete template record reaches a SUBLEQ Program Image");
    if (!image) return;
    std::optional<std::uint32_t> result_address;
    for (const auto& binding : image->exports)
        if (binding.name == "result") result_address = binding.address;
    tt::expect(result_address.has_value(), "image exports the observable result");
    if (!result_address) return;
    subleq::runtime::Machine machine;
    const auto loaded = machine.load(*image);
    tt::expect(bool(loaded), "Native machine loads the compiler-produced image");
    if (!loaded) return;
    const auto event = machine.run(800'000);
    tt::expect(event && event->status == subleq::runtime::Status::frame_ready,
               "Native execution reaches the frame publication");
    tt::expect(machine.memory()[*result_address] == 10,
               "Native execution publishes the two concrete record values' sum");
}

void dependent_record_fields_reach_native_machine() {
    constexpr std::string_view source =
        "template<int Scale> struct FixedVec2 { int x; int y; }; "
        "template<int Scale> struct Ball { "
        "FixedVec2<Scale> position; FixedVec2<Scale> velocity; int radius; }; "
        "const int SCALE = 256; output int result; "
        "Ball<SCALE> ball = Ball<SCALE> { "
        "position: FixedVec2<SCALE> { x: 3, y: 4 }, "
        "velocity: FixedVec2<SCALE> { x: 5, y: 6 }, radius: 7 }; "
        "result = ball.position.x + ball.velocity.y + ball.radius; present();";
    const auto middle = facio::compiler::compile(source);
    tt::expect(bool(middle),
               "selected template record recursively materializes dependent record fields");
    if (!middle) return;
    const auto image = facio::compiler::backends::subleq_target::Pipeline{}.generate(*middle);
    tt::expect(bool(image), "nested concrete record reaches a SUBLEQ Program Image");
    if (!image) return;
    const auto exported = std::ranges::find_if(image->exports,
        [](const auto& binding) { return binding.name == "result"; });
    if (exported == image->exports.end()) {
        tt::expect(false, "nested record image exports result"); return;
    }
    subleq::runtime::Machine machine;
    if (!machine.load(*image)) { tt::expect(false, "nested record image loads"); return; }
    const auto event = machine.run(800'000);
    tt::expect(event && event->status == subleq::runtime::Status::frame_ready &&
               machine.memory()[exported->address] == 16,
               "dependent FixedVec2 fields keep the same Cell layout and values");
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"template record native image"> :
    jh::test::tiny_test::test_definition<"template record native image",
        &tests::canonical_record_instance_reaches_native_machine> {};
template<> struct jh::test::tiny_test::test<"dependent template record native image"> :
    jh::test::tiny_test::test_definition<"dependent template record native image",
        &tests::dependent_record_fields_reach_native_machine> {};
template<> struct jh::test::tiny_test::session<"template record composed"> :
    jh::test::tiny_test::session_definition<"template record composed",
        jh::test::tiny_test::test<"template record native image">,
        jh::test::tiny_test::test<"dependent template record native image">> {};
namespace tests { [[maybe_unused]] const tt::session<"template record composed"> registered{}; }
