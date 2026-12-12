// Test and verification fixture: emit one C artifact for the GNU89 host test.
#include <facio/compiler/compiler.hpp>

#include "backends/gnu89/pipeline.hpp"
#include "backends/gnu89/writer/ostream_writer.hpp"
#include "ports/artifact_writer.hpp"
#include "ports/target.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

static_assert(facio::compiler::ports::TargetBackend<
    facio::compiler::backends::gnu89_target::Pipeline>);
static_assert(facio::compiler::ports::ArtifactWriter<
    facio::compiler::backends::gnu89_target::OstreamWriter,
    facio::compiler::backends::gnu89_target::Artifact>);

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) return 2;
    std::string source_storage;
    std::string_view source =
        "output int answer; answer = 7; present(); halt();";
    if (argc == 3 && std::string_view{argv[2]} == "loops")
        source = "input int limit; output int result; "
                 "procedure accumulate(int n) { "
                 "for (int i = 0; i < n; i += 1) { result += i; } } "
                 "accumulate(limit); present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "aggregate")
        source = "output int data[3]; data = [1, 2, 3]; present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "into")
        source = "output int result; "
                 "procedure store(int value, into int destination) { "
                 "yield(); destination = value; } "
                 "store(9, result); store(11, result); present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "dynamic")
        source = "input int index; output int data[2]; "
                 "procedure store(int value, into int destination) { "
                 "yield(); destination = value; } "
                 "store(9, data[index]); present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "parallel")
        source = "input int index; output int data[2]; "
                 "(data[0], data[index]) = (3, 4); present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "record")
        source = "struct Pair { int low; bool high; }; "
                 "const Pair BASE = Pair { low: 2, high: true }; "
                 "output Pair result; result = BASE; present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "bool-input")
        source = "struct Request { bool enabled; int value; }; "
                 "input Request request; output int answer; "
                 "if (request.enabled) { answer = request.value; } "
                 "present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "input-events")
        source = "input int request; output int response; "
                 "response = request; present(); yield(); "
                 "response = request; present(); wait_input(); "
                 "response = request; present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "fault-path") {
        std::ifstream fixture(FACIO_TEST_SOURCE_CALL_TRACE);
        if (!fixture) return 2;
        source_storage.assign(std::istreambuf_iterator<char>{fixture}, {});
        source = source_storage;
    }
    else if (argc == 3 && std::string_view{argv[2]} == "global-init")
        source = "int base = 2; output int answer; "
                 "answer = base + 3; present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "arithmetic")
        source = "struct Result { int add; int sub; int mul; int div; "
                 "int rem; int neg; bool negative; bool zero; }; "
                 "input int value; output Result result; "
                 "result.add = value + 1; result.sub = value - 1; "
                 "result.mul = value * 3; result.div = value / -1; "
                 "result.rem = value % 3; result.neg = -value; "
                 "result.negative = value < 0; result.zero = !value; "
                 "present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "divide-zero")
        source = "input int divisor; output int result; "
                 "result = 7 / divisor; present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "large-copy")
        source = "input int request[20]; output int data[20]; "
                 "data = request; present(); data[0] += 1; "
                 "data = data; present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "empty-roots")
        source = "present(); halt();";
    else if (argc == 3 && std::string_view{argv[2]} == "anon-const-index")
        source = "input int i; output int r; "
                 "consteval function int[2] make() { return [11, 22]; } "
                 "r = make()[i]; present();";
    else if (argc == 3 && std::string_view{argv[2]} == "local-const-index")
        source = "input int i; output int r; "
                 "procedure p() { const int t[2] = [11, 22]; r = t[i]; } "
                 "p(); present();";
    else if (argc == 3 && std::string_view{argv[2]} == "local-const-scalar")
        source = "input int i; output int r; "
                 "procedure p() { const int t = 22; r = t; } "
                 "p(); present();";
    const auto program = facio::compiler::compile(source);
    if (!program) {
        std::cerr << "FacIO compile error " << static_cast<int>(program.error().code)
                  << " at " << program.error().origin.begin << '\n';
        return 1;
    }
    facio::compiler::backends::gnu89_target::Pipeline backend;
    auto artifact = backend.generate(*program);
    if (!artifact) {
        std::cerr << "GNU89 backend error " << static_cast<int>(artifact.error()) << '\n';
        return 1;
    }
    std::ofstream output(argv[1]);
    if (!output) return 1;
    facio::compiler::backends::gnu89_target::OstreamWriter writer;
    return writer.write(*artifact, output) ? 0 : 1;
}
