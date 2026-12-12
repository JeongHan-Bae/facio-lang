/* Test and verification fixture: frozen dynamic into target and early bounds fault. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-dynamic.c"

static int play(facio_word index, facio_word left, facio_word right)
{
    facio_state state;
    facio_result step;
    facio_word frame[2];
    int turn;
    int yields;
    facio_init(&state);
    if (facio_submit(&state, &index, 1U) != FA_OK) return 1;
    yields = 0;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_YIELD) yields += 1;
        if (step.status == FA_PRESENT) {
            if (facio_read_frame(&state, frame, 2U) != FA_OK ||
                frame[0] != left || frame[1] != right || yields != 1)
                return 2;
            return 0;
        }
        if (step.status != FA_BUDGET && step.status != FA_YIELD)
            return 3;
    }
    return 4;
}

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word index;
    facio_word frame[2];
    facio_fault fault;
    int turn;
    if (play(0U, 9U, 0U) != 0 || play(1U, 0U, 9U) != 0)
        return 1;
    facio_init(&state);
    index = 2U;
    if (facio_submit(&state, &index, 1U) != FA_OK) return 2;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_TRAP || step.used != 1U) return 3;
        fault = facio_last_fault(&state);
        if (fault.reason != FA_FAULT_ARRAY_BOUNDS ||
            facio_read_frame(&state, frame, 2U) != FA_NO_FRAME)
            return 4;
        return 0;
    }
    return 5;
}
