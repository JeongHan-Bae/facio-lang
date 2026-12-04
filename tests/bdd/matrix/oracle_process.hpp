#pragma once

#include <jh/synchronous/ipc/process_launcher.h>

#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

namespace matrix_bdd {
enum class OracleProcessState {
    passed,
    launch_failed,
    abnormal_exit,
    nonzero_exit
};

struct OracleProcessResult {
    OracleProcessState state;
    std::uint32_t code = 0;
    std::string detail;

    [[nodiscard]] bool passed() const noexcept {
        return state == OracleProcessState::passed;
    }

    [[nodiscard]] std::string message() const {
        switch (state) {
        case OracleProcessState::passed:
            return "Python BigInt Oracle exited normally with code 0";
        case OracleProcessState::launch_failed:
            return "Python BigInt Oracle launch failed: " + detail;
        case OracleProcessState::abnormal_exit:
            return "Python BigInt Oracle terminated abnormally: " + detail;
        case OracleProcessState::nonzero_exit:
            return "Python BigInt Oracle exit code " + std::to_string(code);
        }
        return "Python BigInt Oracle returned an unknown process state";
    }
};

OracleProcessResult run_python_oracle(const char* script, const char* image,
                                      const char* vm) {
    using Python = jh::sync::ipc::process_launcher<ORACLE_PYTHON_NAME>;
    try {
        jh::runtime_arr<std::string_view> args{"-B", script, image, vm};
        auto child = Python::start(std::move(args));
        const auto outcome = child.wait();
        const bool passed = outcome && outcome.value() == 0;
        if (passed) return {OracleProcessState::passed, 0, {}};
        if (!outcome) {
            return {OracleProcessState::abnormal_exit, 0,
                    "process exit error " +
                    std::to_string(static_cast<std::uint32_t>(outcome.error()))};
        }
        return {OracleProcessState::nonzero_exit, outcome.value(), {}};
    } catch (const std::exception& error) {
        return {OracleProcessState::launch_failed, 0, error.what()};
    }
}
} // namespace matrix_bdd
