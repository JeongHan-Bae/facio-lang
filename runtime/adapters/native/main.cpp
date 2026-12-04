#include "runner.hpp"

int main(int argc, char** argv) {
    subleq::runtime::Machine machine;
    subleq::runtime::ports::RuntimeComposition<subleq::runtime::Machine,
        subleq::runtime::Machine, subleq::runtime::Machine> composition{machine, machine, machine};
    return subleq::runtime::adapters::run_cli(argc, argv, composition);
}
