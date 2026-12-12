#define TINY_TEST_MAIN
#include <jh/test/tiny_test/tiny_test.hpp>

#include <subleq/runtime/machine.hpp>
#include <subleq/runtime/cpu_storage_resource.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <new>
#include <vector>

namespace tests {

namespace tiny_test = jh::test::tiny_test;

void present_then_halt() {
    subleq::ProgramImage program;
    program.memory_cells = 16;
    program.image = {9, 10, 3, 11, 11, -4, 11, 11, -1, -1, 0, 0};
    subleq::runtime::Machine machine;
    const auto loaded = machine.load(program);
    tiny_test::expect(loaded.has_value(), "valid program loads");
    if (!loaded) return;

    const auto first = machine.run(1);
    tiny_test::expect(first && first->status == subleq::runtime::Status::budget_exhausted,
                      "one instruction exhausts budget");
    tiny_test::expect(machine.memory()[10] == 1, "subtraction updates the counter");

    const auto second = machine.run(1);
    tiny_test::expect(second && second->status == subleq::runtime::Status::frame_ready,
                      "PRESENT yields a frame");
    tiny_test::expect(machine.pc() == 6, "suspend saves the next PC");

    const auto third = machine.run(1);
    tiny_test::expect(third && third->status == subleq::runtime::Status::halted,
                      "next run reaches HALT");
    const auto reset = machine.reset();
    tiny_test::expect(reset.has_value() && machine.memory()[10] == 0,
                      "reset restores the initial image");
}

void wrapped_arithmetic() {
    subleq::ProgramImage program;
    program.memory_cells = 16;
    program.image = {9, 10, 3, 11, 11, -1, 0, 0, 0, 1,
                     std::numeric_limits<std::int32_t>::min(), 0};
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "overflow test program loads");
        return;
    }
    const auto result = machine.run(1);
    tiny_test::expect(result && result->status == subleq::runtime::Status::budget_exhausted,
                      "wrapped result continues execution");
    tiny_test::expect(machine.memory()[10] == std::numeric_limits<std::int32_t>::max(),
                      "INT32_MIN minus one wraps to INT32_MAX");
}

void invalid_operand_is_not_committed() {
    subleq::ProgramImage program;
    program.memory_cells = 16;
    program.image = {99, 10, -1};
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "invalid instruction image loads for dynamic validation");
        return;
    }
    const auto result = machine.run(1);
    tiny_test::expect(!result && result.error() == subleq::runtime::MachineError::invalid_operand,
                      "invalid operand returns an error code");
    tiny_test::expect(machine.cycles() == 0 && machine.memory()[10] == 0,
                      "fault does not commit memory or cycles");
}

void self_modification_uses_fetched_target() {
    subleq::ProgramImage program;
    program.memory_cells = 16;
    program.image = {9, 2, -1, 0, 0, 0, 0, 0, 0, 1};
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "self-modifying program loads");
        return;
    }
    const auto result = machine.run(1);
    tiny_test::expect(result && result->status == subleq::runtime::Status::halted,
                      "branch uses the original -1 target");
    tiny_test::expect(machine.memory()[2] == -2, "instruction target cell was modified");
}

void self_modification_of_next_a() {
    subleq::ProgramImage program;
    program.memory_cells = 16;
    program.image = {12, 3, 3, 14, 13, 6, 15, 15, -1,
                     0, 0, 0, 2, 5, 1, 0};
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "next-A program loads");
        return;
    }
    const auto patch = machine.run(1);
    tiny_test::expect(patch && patch->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 3 && machine.memory()[3] == 12,
                      "first instruction patches the next instruction's A operand");
    const auto execute = machine.run(1);
    tiny_test::expect(execute && execute->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 6 && machine.memory()[13] == 3,
                      "resumed next instruction reads the patched A operand exactly once");
    const auto halted = machine.run(1);
    tiny_test::expect(halted && halted->status == subleq::runtime::Status::halted,
                      "patched-A program reaches halt");
    tiny_test::expect(machine.reset().has_value() && machine.memory()[3] == 14 &&
                      machine.memory()[13] == 5,
                      "reset restores patched code and data after A-operand mutation");
}

void self_modification_of_next_b() {
    subleq::ProgramImage program;
    program.memory_cells = 16;
    program.image = {12, 4, 3, 13, 14, 6, 15, 15, -1,
                     0, 0, 0, 2, 1, 0, 0};
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "next-B program loads");
        return;
    }
    const auto patch = machine.run(1);
    tiny_test::expect(patch && patch->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 3 && machine.memory()[4] == 12,
                      "first instruction patches the next instruction's B operand");
    const auto execute = machine.run(1);
    tiny_test::expect(execute && execute->status == subleq::runtime::Status::budget_exhausted &&
                      machine.memory()[12] == 1 && machine.memory()[14] == 0,
                      "next instruction writes the patched B address, leaving the old B untouched");
}

subleq::ProgramImage distant_patch_program() {
    subleq::ProgramImage program;
    program.memory_cells = 26;
    program.image.resize(24, 0);
    program.image[0] = 20; program.image[1] = 9; program.image[2] = 3;
    program.image[3] = 23; program.image[4] = 23; program.image[5] = 6;
    program.image[6] = 23; program.image[7] = 23; program.image[8] = 9;
    program.image[9] = 22; program.image[10] = 21; program.image[11] = 12;
    program.image[12] = 23; program.image[13] = 23; program.image[14] = -1;
    program.image[20] = 2; program.image[21] = 7;
    program.image[22] = 1;
    return program;
}

void distant_patch_and_budget_resume() {
    auto program = distant_patch_program();
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "distant-patch program loads");
        return;
    }
    const auto first = machine.run(1);
    tiny_test::expect(first && first->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 3 && machine.memory()[9] == 20 && machine.cycles() == 1,
                      "budget cut after distant A mutation commits exactly one instruction");
    const auto middle = machine.run(2);
    tiny_test::expect(middle && middle->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 9 && machine.cycles() == 3,
                      "resume reaches the patched instruction without replaying the mutation");
    const auto target = machine.run(1);
    tiny_test::expect(target && target->status == subleq::runtime::Status::budget_exhausted &&
                      machine.memory()[21] == 5 && machine.cycles() == 4,
                      "distant instruction executes with its patched address");
    tiny_test::expect(machine.reset().has_value() && machine.memory()[9] == 22 &&
                      machine.memory()[21] == 7 && machine.cycles() == 0,
                      "reset restores distant code, data and instruction counter");
}

void invalid_patched_address_faults_before_write() {
    auto program = distant_patch_program();
    program.image[9] = 0;
    program.image[20] = 1;
    subleq::runtime::Machine machine;
    if (!machine.load(program)) {
        tiny_test::expect(false, "invalid-patch program loads before execution");
        return;
    }
    const auto prefix = machine.run(3);
    tiny_test::expect(prefix && prefix->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 9 && machine.memory()[9] == -1 && machine.cycles() == 3,
                      "three instructions expose the patched invalid A address at a budget edge");
    const auto fault = machine.run(1);
    tiny_test::expect(!fault && fault.error() == subleq::runtime::MachineError::invalid_operand &&
                      machine.memory()[21] == 7 && machine.cycles() == 3,
                      "invalid patched operand faults without changing target data or cycles");
}

subleq::ProgramImage input_event_program() {
    subleq::ProgramImage program;
    program.memory_cells = 24;
    program.image = {12, 12, -4, 12, 12, -2, 12, 12, -3,
                     12, 12, -4, 0, 0, 0, 0, 0};
    program.exports = {{"direction", 14, 1, "i32", "write"},
                       {"frame", 16, 1, "i32", "read"}};
    return program;
}

void input_versions_follow_semantic_boundaries() {
    subleq::runtime::Machine machine;
    tiny_test::expect(machine.load(input_event_program()).has_value(), "input program loads");
    tiny_test::expect(machine.submit_inputs({{"direction", {7}}}).has_value(), "first version accepted");
    tiny_test::expect(machine.submit_inputs({{"direction", {8}}}).has_value(), "newer version replaces pending");
    const auto zero = machine.run(0);
    tiny_test::expect(zero && zero->instructions == 0 && machine.memory()[14] == 0,
                      "run zero does not latch input or execute");
    const auto first = machine.run(1);
    tiny_test::expect(first && first->status == subleq::runtime::Status::frame_ready &&
                      machine.memory()[14] == 8 && machine.latched_input_version() == 2,
                      "first execution latches newest complete input");
    tiny_test::expect(machine.submit_inputs({{"direction", {9}}}).has_value(), "new input after present");
    const auto yielded = machine.run(1);
    tiny_test::expect(yielded && yielded->status == subleq::runtime::Status::yielded &&
                      machine.memory()[14] == 9, "present resume latches newer input");
    tiny_test::expect(machine.submit_inputs({{"direction", {10}}}).has_value(), "new input after yield");
    const auto zero_after_yield = machine.run(0);
    tiny_test::expect(zero_after_yield && zero_after_yield->instructions == 0 &&
                      machine.memory()[14] == 9,
                      "submitting after yield does not itself latch input");
    const auto consumed = machine.run(1);
    tiny_test::expect(consumed && consumed->status == subleq::runtime::Status::budget_exhausted &&
                      machine.memory()[14] == 10,
                      "wait_input consumes a pending complete version without a waiting event");
    const auto resumed = machine.run(1);
    tiny_test::expect(resumed && resumed->status == subleq::runtime::Status::frame_ready &&
                      machine.memory()[14] == 10, "execution continues after immediate input consumption");
}

void invalid_snapshot_preserves_previous_version() {
    subleq::runtime::Machine machine;
    tiny_test::expect(machine.load(input_event_program()).has_value(), "snapshot program loads");
    tiny_test::expect(machine.submit_inputs({{"direction", {5}}}).has_value(), "valid version accepted");
    const auto rejected = machine.submit_inputs({{"direction", {6, 7}}});
    tiny_test::expect(!rejected && rejected.error() == subleq::runtime::MachineError::invalid_input,
                      "wrong shape is rejected as one whole version");
    const auto first = machine.run(1);
    tiny_test::expect(first && machine.memory()[14] == 5 && machine.latched_input_version() == 1,
                      "rejected version cannot replace previous complete input");
}

void published_frames_are_owned_snapshots() {
    subleq::ProgramImage program;
    program.memory_cells = 24;
    program.image = {12, 12, -4, 17, 16, 6, 12, 12, -4,
                     12, 12, -1, 0, 0, 0, 0, 0, -1};
    program.exports = {{"frame", 16, 1, "i32", "read"}};
    subleq::runtime::Machine machine;
    tiny_test::expect(machine.load(program).has_value(), "output program loads");
    const auto first = machine.run(1);
    tiny_test::expect(first && first->status == subleq::runtime::Status::frame_ready,
                      "first frame event occurs");
    const auto old_frame = machine.published_frame();
    tiny_test::expect(old_frame && old_frame->at(0).values == std::vector<subleq::Cell>{0},
                      "first frame captures initial output");
    const auto advanced = machine.run(1);
    const auto second = machine.run(1);
    tiny_test::expect(advanced && second && second->status == subleq::runtime::Status::frame_ready &&
                      machine.published_frame()->at(0).values == std::vector<subleq::Cell>{1},
                      "second frame captures updated output");
    tiny_test::expect(old_frame && old_frame->at(0).values == std::vector<subleq::Cell>{0},
                      "retained frame is independent of later guest writes");
    tiny_test::expect(machine.reset().has_value() && old_frame->at(0).values == std::vector<subleq::Cell>{0},
                      "retained frame survives reset");
}

void repeated_reset_restores_patched_code_and_data() {
    auto program = distant_patch_program();
    std::array<std::uint32_t, 26> storage{};
    subleq::runtime::CpuStorageResource resource(storage.data(), storage.size());
    subleq::runtime::Machine machine(&resource);
    tiny_test::expect(machine.load(program).has_value(), "repeat-reset patch image loads");
    const auto* cpu_address = machine.memory_data();
    bool restored_each_time = true;
    for (int replay = 0; replay < 5; ++replay) {
        const auto executed = machine.run(4);
        restored_each_time &= executed &&
            executed->status == subleq::runtime::Status::budget_exhausted &&
            machine.memory()[9] == 20 && machine.memory()[21] == 5;
        const auto reset = machine.reset();
        restored_each_time &= reset && machine.memory_data() == cpu_address &&
            machine.memory()[9] == 22 && machine.memory()[21] == 7 &&
            machine.pc() == 0 && machine.cycles() == 0 &&
            resource.allocations() == 1 && resource.deallocations() == 0;
    }
    tiny_test::expect(restored_each_time,
                      "five Reset cycles restore code/data with one unchanged CPU allocation");
}

void submitted_input_and_old_frames_survive_changes_and_reset() {
    subleq::ProgramImage program;
    program.memory_cells = 24;
    program.image = {12, 12, -4, 17, 16, 6, 12, 12, -4,
                     12, 12, -1, 0, 0, 0, 0, 0, -1};
    program.exports = {{"direction", 14, 1, "i32", "write"},
                       {"frame", 16, 1, "i32", "read"}};
    subleq::runtime::Machine machine;
    tiny_test::expect(machine.load(program).has_value(), "owned-input frame image loads");
    subleq::runtime::FrameSnapshot caller_input{{"direction", {7}}};
    tiny_test::expect(machine.submit_inputs(caller_input).has_value(),
                      "complete input snapshot is submitted");
    caller_input[0].name = "changed_by_caller";
    caller_input[0].values[0] = 99;
    const auto first = machine.run(1);
    const auto old_frame = machine.published_frame();
    tiny_test::expect(first && first->status == subleq::runtime::Status::frame_ready &&
                      machine.memory()[14] == 7 && machine.latched_input_version() == 1 &&
                      old_frame && old_frame->at(0).values == std::vector<subleq::Cell>{0},
                      "mutating caller input cannot change the submitted version");
    const auto advanced = machine.run(1);
    const auto second = machine.run(1);
    const auto next_frame = machine.published_frame();
    tiny_test::expect(advanced && second &&
                      second->status == subleq::runtime::Status::frame_ready &&
                      next_frame && next_frame->at(0).values == std::vector<subleq::Cell>{1} &&
                      old_frame && old_frame->at(0).values == std::vector<subleq::Cell>{0},
                      "later guest writes publish a new frame without mutating the old snapshot");
    bool reset_clean = true;
    for (int replay = 0; replay < 4; ++replay) {
        const auto reset = machine.reset();
        reset_clean &= reset && machine.memory()[3] == 17 && machine.memory()[14] == 0 &&
            machine.memory()[16] == 0 && machine.memory()[17] == -1 &&
            machine.pc() == 0 && machine.cycles() == 0 &&
            machine.pending_input_version() == 0 && machine.latched_input_version() == 0 &&
            !machine.published_frame() &&
            old_frame && old_frame->at(0).values == std::vector<subleq::Cell>{0} &&
            next_frame && next_frame->at(0).values == std::vector<subleq::Cell>{1};
        const auto submitted = machine.submit_inputs({{"direction", {replay + 1}}});
        const auto published = machine.run(1);
        reset_clean &= submitted && published &&
            published->status == subleq::runtime::Status::frame_ready &&
            machine.pending_input_version() == 1 && machine.memory()[14] == replay + 1;
    }
    tiny_test::expect(reset_clean,
                      "four Reset cycles clear current state but preserve retained immutable frames");
}

void language_trap_commits_only_at_event() {
    subleq::ProgramImage program;
    program.memory_cells = 24;
    program.image = {12, 14, 3, 13, 15, 6, 16, 16, -7,
                     0, 0, 0, -2, -3, 0, 0, 0};
    program.diagnostic = subleq::DiagnosticDescriptor{14, 15};
    program.source_sites = {{0, 0}, {1, 2}, {3, 4}, {21, 28}};
    subleq::runtime::Machine machine;
    tiny_test::expect(machine.load(program).has_value(), "diagnostic image loads");
    const auto partial = machine.run(2);
    tiny_test::expect(partial && partial->status == subleq::runtime::Status::budget_exhausted &&
                      !machine.language_trap().has_value(),
                      "partially written diagnostic is not a published language trap");
    const auto trapped = machine.run(1);
    const auto info = machine.language_trap();
    tiny_test::expect(!trapped && trapped.error() == subleq::runtime::MachineError::program_trap &&
                      info.has_value(), "trap event commits structured language diagnostic");
    tiny_test::expect(info && info->reason == subleq::LanguageTrapReason::array_bounds &&
                      info->source_site_id == 3 && info->source == subleq::SourceSite{21, 28},
                      "committed diagnostic retains reason and exact source span");
    const auto again = machine.run(1);
    tiny_test::expect(!again && again.error() == subleq::runtime::MachineError::not_resumable &&
                      machine.language_trap() == info,
                      "language trap persists as one terminal event");
}

void same_content_is_new_version_and_reset_clears_it() {
    subleq::ProgramImage program;
    program.memory_cells = 24;
    program.image = {12, 12, -3, 12, 12, -4, 12, 12, -1,
                     0, 0, 0, 0, 0, 0, 0, 0};
    program.exports = {{"direction", 14, 1, "i32", "write"},
                       {"frame", 16, 1, "i32", "read"}};
    subleq::runtime::Machine machine;
    tiny_test::expect(machine.load(program).has_value(), "wait-version program loads");
    tiny_test::expect(machine.submit_inputs({{"direction", {7}}}).has_value(),
                      "first version submitted");
    const auto waiting = machine.run(1);
    tiny_test::expect(waiting && waiting->status == subleq::runtime::Status::waiting_input &&
                      machine.latched_input_version() == 1,
                      "wait requires a strictly newer version");
    const auto zero = machine.run(0);
    tiny_test::expect(zero && zero->status == subleq::runtime::Status::waiting_input &&
                      machine.latched_input_version() == 1,
                      "zero budget while waiting does not consume input");
    tiny_test::expect(machine.submit_inputs({{"direction", {7}}}).has_value(),
                      "same content is still a new submission");
    const auto resumed = machine.run(1);
    tiny_test::expect(resumed && resumed->status == subleq::runtime::Status::frame_ready &&
                      machine.latched_input_version() == 2,
                      "same-content newer version resumes wait");
    tiny_test::expect(machine.reset().has_value() &&
                      machine.latched_input_version() == 0 &&
                      machine.memory()[14] == 0 && !machine.published_frame(),
                      "reset clears pending/latched versions, input memory and published event");
}

void bounded_memory_and_call_budget() {
    subleq::ProgramImage too_large;
    too_large.memory_cells = subleq::max_memory_cells + 1;
    too_large.image = {0, 0, -1};
    subleq::runtime::Machine machine;
    const auto rejected = machine.load(too_large);
    tiny_test::expect(!rejected && rejected.error() == subleq::runtime::MachineError::invalid_image,
                      "machine refuses Arena capacity above one million cells");

    subleq::ProgramImage looping;
    looping.memory_cells = 16;
    looping.image = {0, 0, 0};
    tiny_test::expect(machine.load(looping).has_value(), "bounded looping image loads");
    const auto first = machine.run(7);
    tiny_test::expect(first && first->status == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 0 && machine.cycles() == 7,
                      "infinite loop stops at its exact instruction budget");
    const auto zero = machine.run(0);
    tiny_test::expect(zero && zero->instructions == 0 && machine.cycles() == 7,
                      "zero budget leaves machine state unchanged");
    const auto excessive = machine.run(subleq::max_instruction_budget + 1);
    tiny_test::expect(!excessive &&
                      excessive.error() == subleq::runtime::MachineError::invalid_budget &&
                      machine.status() == subleq::runtime::Status::budget_exhausted &&
                      machine.pc() == 0 && machine.cycles() == 7,
                      "oversized single-call budget returns an error before executing");
    const auto resumed = machine.run(5);
    tiny_test::expect(resumed && resumed->instructions == 5 && machine.cycles() == 12,
                      "rejected budget does not prevent a later bounded resume");

    subleq::ProgramImage maximum;
    maximum.memory_cells = subleq::max_memory_cells;
    maximum.image = {0, 0, -1};
    tiny_test::expect(machine.load(maximum).has_value(),
                      "machine accepts exactly one million Arena cells");
}

void bounded_program_metadata() {
    subleq::ProgramImage image;
    image.memory_cells = 16;
    image.image = {0, 0, -1};
    image.exports.assign(subleq::max_export_bindings + 1,
                         subleq::ExportDescriptor{"frame", 8, 1, "i32", "read"});
    subleq::runtime::Machine machine;
    const auto too_many_exports = machine.load(image);
    tiny_test::expect(!too_many_exports &&
        too_many_exports.error() == subleq::runtime::MachineError::resource_limit_exceeded,
        "export descriptor count is bounded before copying the Program Image");

    image.exports.clear();
    image.source_sites.assign(subleq::max_source_sites + 1, subleq::SourceSite{0, 0});
    const auto too_many_sites = machine.load(image);
    tiny_test::expect(!too_many_sites &&
        too_many_sites.error() == subleq::runtime::MachineError::resource_limit_exceeded,
        "source-site table is bounded before copying the Program Image");

    image.source_sites.clear();
    image.memory_cells = subleq::max_memory_cells;
    image.exports = {{"whole_a", 0, subleq::max_memory_cells, "i32", "read"},
                     {"whole_b", 0, subleq::max_memory_cells, "i32", "read"}};
    const auto duplicate_volume = machine.load(image);
    tiny_test::expect(!duplicate_volume &&
        duplicate_volume.error() == subleq::runtime::MachineError::resource_limit_exceeded,
        "cumulative export cells are bounded even when each range is individually valid");
}

void fixed_cpu_storage_lifecycle() {
    std::array<std::uint32_t, 16> storage{};
    subleq::runtime::CpuStorageResource resource(storage.data(), storage.size());
    {
        subleq::runtime::Machine machine(&resource);
        subleq::ProgramImage program;
        program.memory_cells = 16;
        program.image = {0, 0, 0};
        tiny_test::expect(machine.load(program).has_value() &&
                          machine.memory_data() == storage.data() &&
                          resource.allocations() == 1 && resource.occupied(),
                          "runtime_arr binds its only CPU allocation to caller-owned storage");
        const auto first = machine.run(7);
        tiny_test::expect(first && first->status == subleq::runtime::Status::budget_exhausted &&
                          resource.allocations() == 1 && machine.memory_data() == storage.data(),
                          "Run uses the same fixed CPU address without reacquiring storage");
        tiny_test::expect(machine.reset().has_value() &&
                          machine.memory_data() == storage.data() &&
                          machine.memory().size() == 16 && resource.allocations() == 1 &&
                          resource.deallocations() == 0 && machine.cycles() == 0,
                          "Reset restores the image without reallocating CPU memory");
        bool rejected_occupied = false;
        try { (void)resource.allocate(4, alignof(std::uint32_t)); }
        catch (const std::bad_alloc&) { rejected_occupied = true; }
        tiny_test::expect(rejected_occupied,
                          "fixed resource refuses a second simultaneous CPU allocation");
    }
    tiny_test::expect(!resource.occupied() && resource.allocations() == 1 &&
                      resource.deallocations() == 1,
                      "Machine destruction releases its lease but does not free backing storage");
    bool rejected_oversize = false;
    bool rejected_alignment = false;
    try { (void)resource.allocate(17 * sizeof(std::uint32_t), alignof(std::uint32_t)); }
    catch (const std::bad_alloc&) { rejected_oversize = true; }
    try { (void)resource.allocate(4, alignof(std::uint64_t)); }
    catch (const std::bad_alloc&) { rejected_alignment = true; }
    tiny_test::expect(rejected_oversize && rejected_alignment &&
                      resource.allocations() == 1,
                      "oversize and unsupported alignment fail with no Heap fallback");
}

void two_native_machines_are_isolated() {
    subleq::ProgramImage first;
    first.memory_cells = 24;
    first.image = {13, 13, -4, 13, 13, -3, 13, 13, -7,
                   0, 0, 11, 0, 0, 1, 0};
    first.exports = {{"direction", 10, 1, "i32", "write"},
                     {"frame_a", 11, 1, "i32", "read"}};
    first.source_sites = {{5, 6}};
    first.diagnostic = subleq::DiagnosticDescriptor{14, 15};
    auto second = first;
    second.image[8] = -1;
    second.image[11] = 22;
    second.exports[0].name = "other_input";
    second.exports[1].name = "frame_b";
    second.diagnostic.reset();

    subleq::runtime::Machine a;
    subleq::runtime::Machine b;
    tiny_test::expect(a.load(first) && b.load(second) &&
                      a.memory_data() != b.memory_data(),
                      "two Native VMs own distinct CPU storage");
    const auto first_input = a.submit_inputs({{"direction", {7}}});
    const auto first_present = a.run(1);
    tiny_test::expect(first_input && first_present &&
                      first_present->status == subleq::runtime::Status::frame_ready &&
                      a.memory()[10] == 7 && a.pc() == 3 &&
                      a.pending_input_version() == 1 && a.latched_input_version() == 1,
                      "first VM publishes after locking its own input version");
    tiny_test::expect(b.memory()[10] == 0 && b.pc() == 0 && b.cycles() == 0 &&
                      b.pending_input_version() == 0 && !b.published_frame() &&
                      !b.language_trap(),
                      "first VM execution leaves the second VM untouched");
    const auto second_input = b.submit_inputs({{"other_input", {9}}});
    const auto second_present = b.run(1);
    tiny_test::expect(second_input && second_present &&
                      second_present->status == subleq::runtime::Status::frame_ready,
                      "second VM accepts only its own export registry");
    const auto frame_a = a.published_frame();
    const auto frame_b = b.published_frame();
    tiny_test::expect(frame_a && frame_b && frame_a->size() == 1 && frame_b->size() == 1 &&
                      (*frame_a)[0].name == "frame_a" && (*frame_a)[0].values == std::vector<subleq::Cell>{11} &&
                      (*frame_b)[0].name == "frame_b" && (*frame_b)[0].values == std::vector<subleq::Cell>{22},
                      "published snapshots and names remain VM-local");

    const auto first_new_input = a.submit_inputs({{"direction", {8}}});
    const auto first_wait = a.run(1);
    tiny_test::expect(first_new_input && first_wait &&
                      first_wait->status == subleq::runtime::Status::waiting_input &&
                      a.pc() == 6 && a.latched_input_version() == 2 &&
                      b.pc() == 3 && b.latched_input_version() == 1,
                      "first VM wait event and version do not advance second VM");
    const auto second_new_input = b.submit_inputs({{"other_input", {10}}});
    const auto second_wait = b.run(1);
    tiny_test::expect(second_new_input && second_wait &&
                      second_wait->status == subleq::runtime::Status::waiting_input &&
                      b.pc() == 6 && b.latched_input_version() == 2,
                      "second VM reaches its own wait event");
    tiny_test::expect(a.submit_inputs({{"direction", {12}}}).has_value(),
                      "first VM receives a fresh wait version");
    const auto trapped = a.run(1);
    const auto diagnostic = a.language_trap();
    tiny_test::expect(!trapped && trapped.error() == subleq::runtime::MachineError::program_trap &&
                      diagnostic && diagnostic->reason == subleq::LanguageTrapReason::explicit_trap &&
                      diagnostic->source == subleq::SourceSite{5, 6} &&
                      b.status() == subleq::runtime::Status::waiting_input && !b.language_trap(),
                      "first VM diagnosis does not appear in the waiting second VM");
    const auto second_final_input = b.submit_inputs({{"other_input", {13}}});
    const auto second_halt = b.run(1);
    tiny_test::expect(second_final_input && second_halt &&
                      second_halt->status == subleq::runtime::Status::halted &&
                      !b.language_trap() && b.memory()[10] == 13,
                      "second VM halts independently with its own input and no diagnosis");
    tiny_test::expect(a.reset().has_value() && a.memory()[10] == 0 && a.pc() == 0 &&
                      a.pending_input_version() == 0 && !a.published_frame() && !a.language_trap() &&
                      b.status() == subleq::runtime::Status::halted &&
                      b.pending_input_version() == 3 && b.published_frame() == frame_b,
                      "resetting first VM cannot clear the second VM state or old frame");
}

} // namespace tests

template<>
struct jh::test::tiny_test::test<"present then halt">
    : jh::test::tiny_test::test_definition<"present then halt", &tests::present_then_halt> {};

template<>
struct jh::test::tiny_test::test<"wrapped arithmetic">
    : jh::test::tiny_test::test_definition<"wrapped arithmetic", &tests::wrapped_arithmetic> {};

template<>
struct jh::test::tiny_test::test<"invalid operand">
    : jh::test::tiny_test::test_definition<"invalid operand", &tests::invalid_operand_is_not_committed> {};

template<>
struct jh::test::tiny_test::test<"self modification">
    : jh::test::tiny_test::test_definition<"self modification", &tests::self_modification_uses_fetched_target> {};
template<> struct jh::test::tiny_test::test<"next A mutation"> :
    jh::test::tiny_test::test_definition<"next A mutation", &tests::self_modification_of_next_a> {};
template<> struct jh::test::tiny_test::test<"next B mutation"> :
    jh::test::tiny_test::test_definition<"next B mutation", &tests::self_modification_of_next_b> {};
template<> struct jh::test::tiny_test::test<"distant mutation budget"> :
    jh::test::tiny_test::test_definition<"distant mutation budget", &tests::distant_patch_and_budget_resume> {};
template<> struct jh::test::tiny_test::test<"invalid patched operand"> :
    jh::test::tiny_test::test_definition<"invalid patched operand", &tests::invalid_patched_address_faults_before_write> {};

template<>
struct jh::test::tiny_test::test<"input version boundaries">
    : jh::test::tiny_test::test_definition<"input version boundaries", &tests::input_versions_follow_semantic_boundaries> {};

template<>
struct jh::test::tiny_test::test<"invalid input snapshot">
    : jh::test::tiny_test::test_definition<"invalid input snapshot", &tests::invalid_snapshot_preserves_previous_version> {};

template<>
struct jh::test::tiny_test::test<"owned published frames">
    : jh::test::tiny_test::test_definition<"owned published frames", &tests::published_frames_are_owned_snapshots> {};
template<> struct jh::test::tiny_test::test<"repeat reset code data"> :
    jh::test::tiny_test::test_definition<"repeat reset code data", &tests::repeated_reset_restores_patched_code_and_data> {};
template<> struct jh::test::tiny_test::test<"owned input and old frames"> :
    jh::test::tiny_test::test_definition<"owned input and old frames", &tests::submitted_input_and_old_frames_survive_changes_and_reset> {};

template<>
struct jh::test::tiny_test::test<"language trap event commit">
    : jh::test::tiny_test::test_definition<"language trap event commit", &tests::language_trap_commits_only_at_event> {};

template<>
struct jh::test::tiny_test::test<"same-content version and reset">
    : jh::test::tiny_test::test_definition<"same-content version and reset", &tests::same_content_is_new_version_and_reset_clears_it> {};
template<> struct jh::test::tiny_test::test<"bounded Arena and budget"> :
    jh::test::tiny_test::test_definition<"bounded Arena and budget", &tests::bounded_memory_and_call_budget> {};
template<> struct jh::test::tiny_test::test<"bounded Program Image metadata"> :
    jh::test::tiny_test::test_definition<"bounded Program Image metadata", &tests::bounded_program_metadata> {};
template<> struct jh::test::tiny_test::test<"fixed CPU storage lifecycle"> :
    jh::test::tiny_test::test_definition<"fixed CPU storage lifecycle", &tests::fixed_cpu_storage_lifecycle> {};
template<> struct jh::test::tiny_test::test<"two Native VMs isolated"> :
    jh::test::tiny_test::test_definition<"two Native VMs isolated", &tests::two_native_machines_are_isolated> {};

template<>
struct jh::test::tiny_test::session<"runtime machine">
    : jh::test::tiny_test::session_definition<
          "runtime machine",
          jh::test::tiny_test::test<"present then halt">,
          jh::test::tiny_test::test<"wrapped arithmetic">,
          jh::test::tiny_test::test<"invalid operand">,
          jh::test::tiny_test::test<"self modification">,
          jh::test::tiny_test::test<"next A mutation">,
          jh::test::tiny_test::test<"next B mutation">,
          jh::test::tiny_test::test<"distant mutation budget">,
          jh::test::tiny_test::test<"invalid patched operand">,
          jh::test::tiny_test::test<"input version boundaries">,
          jh::test::tiny_test::test<"invalid input snapshot">,
          jh::test::tiny_test::test<"owned published frames">,
          jh::test::tiny_test::test<"repeat reset code data">,
          jh::test::tiny_test::test<"owned input and old frames">,
          jh::test::tiny_test::test<"language trap event commit">,
          jh::test::tiny_test::test<"same-content version and reset">,
          jh::test::tiny_test::test<"bounded Arena and budget">,
          jh::test::tiny_test::test<"bounded Program Image metadata">,
          jh::test::tiny_test::test<"fixed CPU storage lifecycle">,
          jh::test::tiny_test::test<"two Native VMs isolated">> {};

namespace tests {
[[maybe_unused]] const tiny_test::session<"runtime machine"> registered_runtime_machine{};
}
