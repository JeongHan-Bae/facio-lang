/* Test and verification fixture: invalid nested bool is rejected before input commit. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-bool-input.c"

static int run_case(facio_word enabled, facio_word expected)
{
    facio_state state;
    facio_result step;
    facio_word request[2];
    facio_word frame;
    int turn;
    facio_init(&state);
    request[0] = 2U;
    request[1] = 7U;
    if (facio_submit(&state, request, 2U) != FA_BAD_INPUT) return 1;
    request[0] = enabled;
    if (facio_submit(&state, request, 2U) != FA_OK) return 2;
    for (turn = 0; turn < 20; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT) return 3;
        if (facio_read_frame(&state, &frame, 1U) != FA_OK ||
            frame != expected) return 4;
        return 0;
    }
    return 5;
}

int main(void)
{
    if (run_case(1U, 7U) != 0) return 1;
    if (run_case(0U, 0U) != 0) return 2;
    return 0;
}
