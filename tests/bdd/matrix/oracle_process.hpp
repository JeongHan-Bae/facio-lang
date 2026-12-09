#pragma once

#include <jh/synchronous/ipc/process_launcher.h>
#include <subleq/runtime/machine.hpp>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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

OracleProcessResult run_python_oracle(const char* script, const char* rows_path) {
    using Python = jh::sync::ipc::process_launcher<ORACLE_PYTHON_NAME>;
    try {
        jh::runtime_arr<std::string_view> args{"-B", script, rows_path};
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

struct OracleBatchResult {
    bool passed;
    std::string message;
};

struct OracleRowsCleanup {
    std::filesystem::path path;

    ~OracleRowsCleanup() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

OracleBatchResult check_python_oracle(subleq::runtime::Machine& machine,
                                      const char* script, const char* rows_path,
                                      std::size_t request_length,
                                      std::size_t response_length,
                                      std::size_t expected_cases) {
    OracleRowsCleanup cleanup{rows_path};
    std::error_code removal_error;
    std::filesystem::remove(cleanup.path, removal_error);
    if (removal_error) return {false, "cannot clear prior Oracle rows: " + removal_error.message()};

    const auto process = run_python_oracle(script, rows_path);
    if (!process.passed()) return {false, process.message()};
    std::ifstream rows(cleanup.path);
    if (!rows) return {false, "Python Oracle produced no rows"};

    std::string line;
    std::size_t checked = 0;
    while (std::getline(rows, line)) {
        std::istringstream input(line);
        std::string token;
        std::vector<subleq::Cell> values;
        while (input >> token) {
            std::int64_t number = 0;
            const auto [end, error] = std::from_chars(
                token.data(), token.data() + token.size(), number);
            if (error != std::errc{} || end != token.data() + token.size() ||
                number < std::numeric_limits<subleq::Cell>::min() ||
                number > std::numeric_limits<subleq::Cell>::max())
                return {false, "invalid Oracle Cell at case " + std::to_string(checked)};
            values.push_back(static_cast<subleq::Cell>(number));
        }
        if (checked >= expected_cases || values.size() != request_length + response_length)
            return {false, "invalid Oracle row width or count at case " + std::to_string(checked)};

        std::vector<subleq::Cell> request(values.begin(),
            values.begin() + static_cast<std::ptrdiff_t>(request_length));
        const std::vector<subleq::Cell> expected(
            values.begin() + static_cast<std::ptrdiff_t>(request_length), values.end());
        if (!machine.reset() ||
            !machine.submit_inputs({{"request", std::move(request)}}))
            return {false, "Native Oracle request rejected at case " + std::to_string(checked)};

        std::size_t publications = 0;
        bool halted = false;
        std::vector<subleq::Cell> actual;
        for (std::size_t slice = 0; slice < 100'000; ++slice) {
            const auto step = machine.run(500'000);
            if (!step) return {false, "Native Oracle execution failed at case " + std::to_string(checked)};
            if (step->status == subleq::runtime::Status::budget_exhausted) continue;
            if (step->status == subleq::runtime::Status::frame_ready) {
                ++publications;
                const auto frame = machine.published_frame();
                if (!frame || frame->size() != 1 || frame->front().name != "response" ||
                    frame->front().values.size() != response_length)
                    return {false, "Native Oracle frame invalid at case " + std::to_string(checked)};
                actual = frame->front().values;
                continue;
            }
            halted = step->status == subleq::runtime::Status::halted;
            break;
        }
        if (!halted || publications != 1 || actual != expected)
            return {false, "Native result differs from Python BigInt at case " + std::to_string(checked)};
        ++checked;
    }
    if (rows.bad() || checked != expected_cases)
        return {false, "Python Oracle row count or read failed"};
    return {true, "Python BigInt Oracle matched " + std::to_string(checked) + " Native requests"};
}
} // namespace matrix_bdd
