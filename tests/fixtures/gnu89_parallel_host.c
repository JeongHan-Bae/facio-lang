/* Test and verification fixture: parallel targets validate before any commit. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-parallel.c"

static int run_case(facio_word index, facio_status expected,
                    facio_fault_reason reason)
{
    facio_state state;
    facio_result step;
    facio_fault fault;
    facio_word frame[2];
    int turn;
    facio_init(&state);
    if (facio_submit(&state, &index, 1U) != FA_OK) return 1;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != expected) return 2;
        if (expected == FA_PRESENT) {
            if (facio_read_frame(&state, frame, 2U) != FA_OK ||
                frame[0] != 3U || frame[1] != 4U) return 3;
        } else {
            fault = facio_last_fault(&state);
            if (fault.reason != reason ||
                facio_read_frame(&state, frame, 2U) != FA_NO_FRAME)
                return 4;
            if (reason == FA_FAULT_TARGET_OVERLAP &&
                (fault.target_a_end <= fault.target_a_begin ||
                 fault.target_b_end <= fault.target_b_begin ||
                 fault.target_a_begin == fault.target_b_begin))
                return 7;
            if (reason == FA_FAULT_ARRAY_BOUNDS &&
                (fault.target_a_begin != 0U || fault.target_b_begin != 0U))
                return 8;
            if (state.cells[1] != 0U || state.cells[2] != 0U) return 5;
        }
        return 0;
    }
    return 6;
}

int main(void)
{
    if (run_case(1U, FA_PRESENT, FA_FAULT_NONE) != 0) return 1;
    if (run_case(0U, FA_TRAP, FA_FAULT_TARGET_OVERLAP) != 0) return 2;
    if (run_case(2U, FA_TRAP, FA_FAULT_ARRAY_BOUNDS) != 0) return 3;
    return 0;
}
