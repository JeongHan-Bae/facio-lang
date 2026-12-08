#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"

#include <cstddef>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tests {
namespace tt = jh::test::tiny_test;
using subleq::runtime::Machine;
using subleq::runtime::MachineError;

constexpr std::string_view valid_json =
    R"({"format":"subleq-program","version":1,"abi":1,"machine":{"cell_bits":32,"memory_cells":16,"entry_point":0},"image":[0,0,-1],"exports":{"frame":{"address":8,"length":1,"type":"i32","access":"read"}}})";

std::string replace_once(std::string text, std::string_view old_value,
                         std::string_view new_value) {
    const auto at = text.find(old_value);
    if (at == std::string::npos) throw std::runtime_error("test JSON pattern missing");
    text.replace(at, old_value.size(), new_value);
    return text;
}

bool rejected_by_reader(const std::string& encoded) {
    std::istringstream input(encoded);
    try {
        (void)subleq::runtime::adapters::read_program(input);
        return false;
    } catch (const std::exception&) {
        return true;
    }
}

bool rejected_by_machine(const std::string& encoded, MachineError error) {
    std::istringstream input(encoded);
    const auto image = subleq::runtime::adapters::read_program(input);
    Machine machine;
    const auto result = machine.load(image);
    return !result && result.error() == error;
}

void valid_image_and_dynamic_fault() {
    std::istringstream input{std::string(valid_json)};
    const auto image = subleq::runtime::adapters::read_program(input);
    Machine machine;
    tt::expect(machine.load(image).has_value(), "bounded reader accepts a valid image");
    const auto halted = machine.run(1);
    tt::expect(halted && halted->status == subleq::runtime::Status::halted,
               "valid JSON image executes HALT");

    const auto bad_operand = replace_once(std::string(valid_json),
                                          R"("image":[0,0,-1])", R"("image":[99,0,-1])");
    std::istringstream dynamic_input(bad_operand);
    const auto dynamic_image = subleq::runtime::adapters::read_program(dynamic_input);
    Machine dynamic;
    tt::expect(dynamic.load(dynamic_image).has_value(),
               "dynamic operand is checked when executed");
    const auto result = dynamic.run(1);
    tt::expect(!result && result.error() == MachineError::invalid_operand &&
               dynamic.cycles() == 0 && dynamic.status() == subleq::runtime::Status::faulted,
               "out-of-range dynamic operand faults without committing instruction");
}

void reject_cell_types_and_ranges() {
    constexpr std::string_view cell = R"("image":[0,0,-1])";
    for (const auto invalid : {R"("image":[0.5,0,-1])",
                               R"("image":["0",0,-1])",
                               R"("image":[2147483648,0,-1])",
                               R"("image":[-2147483649,0,-1])"})
        tt::expect(rejected_by_reader(replace_once(std::string(valid_json), cell, invalid)),
                   "non-Int32 image cell is rejected before loading");
    tt::expect(rejected_by_reader(replace_once(std::string(valid_json),
                   R"("cell_bits":32)", R"("cell_bits":64)")),
               "incompatible Cell width is rejected by reader");
}

void reject_image_entry_and_export_bounds() {
    tt::expect(rejected_by_machine(replace_once(std::string(valid_json),
                   R"("memory_cells":16)", R"("memory_cells":2)"),
                   MachineError::invalid_image),
               "image longer than declared memory is rejected");
    tt::expect(rejected_by_machine(replace_once(std::string(valid_json),
                   R"("entry_point":0)", R"("entry_point":14)"),
                   MachineError::invalid_entry_point),
               "entry cannot fetch three cells at memory end");
    tt::expect(rejected_by_machine(replace_once(std::string(valid_json),
                   R"("address":8,"length":1)", R"("address":15,"length":2)"),
                   MachineError::invalid_export),
               "export range cannot exceed memory");
    tt::expect(rejected_by_machine(replace_once(std::string(valid_json),
                   R"("address":8,"length":1)", R"("address":8,"length":4294967295)"),
                   MachineError::invalid_export),
               "export length cannot wrap around memory bound");
    tt::expect(rejected_by_reader(replace_once(std::string(valid_json),
                   R"("address":8)", R"("address":-1)")),
               "negative address is rejected by reader");
}

void reject_versions_and_shape() {
    tt::expect(rejected_by_machine(replace_once(std::string(valid_json),
                   R"("abi":1)", R"("abi":2)"),
                   MachineError::unsupported_version),
               "incompatible control ABI is rejected at load");
    tt::expect(rejected_by_machine(replace_once(std::string(valid_json),
                   R"("version":1)", R"("version":2)"),
                   MachineError::unsupported_version),
               "incompatible format version is rejected at load");
    tt::expect(rejected_by_reader(replace_once(std::string(valid_json),
                   R"("exports":{"frame":{"address":8,"length":1,"type":"i32","access":"read"}})",
                   R"("exports":[])")),
               "exports must be an object");
}

void reject_resource_exhaustion() {
    std::string deep(valid_json);
    deep.pop_back();
    deep += ",\"extra\":" + std::string(40, '[') + "0" + std::string(40, ']') + "}";
    tt::expect(rejected_by_reader(deep), "deeply nested unknown field is rejected during parsing");
    std::string large(32 * 1024 * 1024 + 1, ' ');
    tt::expect(rejected_by_reader(large), "JSON text over 32 MiB is rejected before parsing");
    std::string many_nodes(valid_json);
    many_nodes.pop_back();
    many_nodes += ",\"extra\":[0";
    for (std::size_t node = 0; node < 1'500'000; ++node) many_nodes += ",0";
    many_nodes += "]}";
    tt::expect(rejected_by_reader(many_nodes),
               "small JSON text with excessive node count is rejected during parsing");
}

void independent_producer_image() {
    std::ifstream input(RUNTIME_INDEPENDENT_IMAGE);
    tt::expect(input.good(), "independent fixture is available without the compiler");
    if (!input) return;
    const auto image = subleq::runtime::adapters::read_program(input);
    Machine machine;
    const auto loaded = machine.load(image);
    tt::expect(loaded.has_value(), "independently constructed image loads");
    if (!loaded) return;
    const auto presented = machine.run(2);
    tt::expect(presented && presented->status == subleq::runtime::Status::frame_ready &&
                   machine.pc() == 6 && machine.cycles() == 2,
               "independent image reaches PRESENT after two instructions");
    const auto frame = machine.published_frame();
    tt::expect(frame && frame->size() == 1 && (*frame)[0].name == "result" &&
                   (*frame)[0].values == std::vector<subleq::Cell>{42},
               "independent image publishes result 42");
    const auto halted = machine.run(1);
    tt::expect(halted && halted->status == subleq::runtime::Status::halted &&
                   machine.pc() == 6 && machine.cycles() == 3,
               "independent image halts on resume");
}

void export_object_permutations() {
    constexpr std::string_view original =
        R"("exports":{"frame":{"address":8,"length":1,"type":"i32","access":"read"}})";
    constexpr std::string_view zeta_first =
        R"("exports":{"zeta":{"address":8,"length":1,"type":"i32","access":"read"},"alpha":{"address":9,"length":1,"type":"i32","access":"read"}})";
    constexpr std::string_view alpha_first =
        R"("exports":{"alpha":{"address":9,"length":1,"type":"i32","access":"read"},"zeta":{"address":8,"length":1,"type":"i32","access":"read"}})";
    for (const auto permutation : {zeta_first, alpha_first}) {
        std::istringstream input(replace_once(std::string(valid_json), original, permutation));
        const auto image = subleq::runtime::adapters::read_program(input);
        tt::expect(image.exports.size() == 2 && image.exports[0].name == "alpha" &&
                   image.exports[1].name == "zeta",
                   "JSON object member order cannot choose Native binding indices");
        Machine machine;
        const auto loaded = machine.load(image);
        tt::expect(bool(loaded), "permuted export object loads");
        if (!loaded) continue;
        const auto halted = machine.run(1);
        tt::expect(halted && halted->status == subleq::runtime::Status::halted &&
                   machine.pc() == 0 && machine.cycles() == 1,
                   "permuting JSON object members leaves machine execution unchanged");
    }
}
} // namespace tests

template<> struct jh::test::tiny_test::test<"JSON valid and dynamic fault"> :
    jh::test::tiny_test::test_definition<"JSON valid and dynamic fault", &tests::valid_image_and_dynamic_fault> {};
template<> struct jh::test::tiny_test::test<"JSON Cell bounds"> :
    jh::test::tiny_test::test_definition<"JSON Cell bounds", &tests::reject_cell_types_and_ranges> {};
template<> struct jh::test::tiny_test::test<"JSON memory bounds"> :
    jh::test::tiny_test::test_definition<"JSON memory bounds", &tests::reject_image_entry_and_export_bounds> {};
template<> struct jh::test::tiny_test::test<"JSON version and shape"> :
    jh::test::tiny_test::test_definition<"JSON version and shape", &tests::reject_versions_and_shape> {};
template<> struct jh::test::tiny_test::test<"JSON resource bounds"> :
    jh::test::tiny_test::test_definition<"JSON resource bounds", &tests::reject_resource_exhaustion> {};
template<> struct jh::test::tiny_test::test<"Independent producer image"> :
    jh::test::tiny_test::test_definition<"Independent producer image", &tests::independent_producer_image> {};
template<> struct jh::test::tiny_test::test<"JSON export permutation"> :
    jh::test::tiny_test::test_definition<"JSON export permutation",
        &tests::export_object_permutations> {};
template<> struct jh::test::tiny_test::session<"runtime JSON boundary"> :
    jh::test::tiny_test::session_definition<"runtime JSON boundary",
        jh::test::tiny_test::test<"JSON valid and dynamic fault">,
        jh::test::tiny_test::test<"JSON Cell bounds">,
        jh::test::tiny_test::test<"JSON memory bounds">,
        jh::test::tiny_test::test<"JSON version and shape">,
        jh::test::tiny_test::test<"JSON resource bounds">,
        jh::test::tiny_test::test<"JSON export permutation">,
        jh::test::tiny_test::test<"Independent producer image">> {};
namespace tests { [[maybe_unused]] const tt::session<"runtime JSON boundary"> registered{}; }
