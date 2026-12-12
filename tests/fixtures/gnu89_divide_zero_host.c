/* Test and verification fixture: runtime division error precedes publication. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-divide-zero.c"

static int check_zero(void)
{
    facio_state state;
    facio_result step;
    facio_fault fault;
    facio_word divisor;
    facio_word frame;
    int turn;
    divisor = 0U;
    frame = 99U;
    facio_init(&state);
    if (facio_submit(&state, &divisor, 1U) != FA_OK) return 1;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_TRAP || step.used != 1U) return 2;
        fault = facio_last_fault(&state);
        if (fault.reason != FA_FAULT_DIVISION_BY_ZERO ||
            fault.end <= fault.begin || fault.depth != 1U ||
            fault.frames[0].procedure_id != UINT_MAX)
            return 3;
        if (facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME ||
            frame != 99U)
            return 4;
        if (facio_run(&state, 0U).status != FA_TRAP ||
            facio_run(&state, 1U).used != 0U)
            return 5;
        return 0;
    }
    return 6;
}

static int check_negative(void)
{
    facio_state state;
    facio_result step;
    facio_word divisor;
    facio_word frame;
    int turn;
    divisor = 0xfffffffeU;
    facio_init(&state);
    if (facio_submit(&state, &divisor, 1U) != FA_OK) return 1;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT) return 2;
        if (facio_read_frame(&state, &frame, 1U) != FA_OK ||
            frame != 0xfffffffdU)
            return 3;
        return 0;
    }
    return 4;
}

int main(void)
{
    if (check_zero() != 0) return 1;
    if (check_negative() != 0) return 2;
    return 0;
}
