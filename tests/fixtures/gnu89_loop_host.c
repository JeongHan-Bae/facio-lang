/* Test and verification fixture: caller-owned state and bounded GNU89 loop execution. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-loops.c"

static int run_to_frame(facio_state *state, facio_word expected)
{
    facio_result step;
    facio_word frame;
    int turn;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(state, 1U);
        if (step.used != 1U) return 1;
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT) return 2;
        frame = 99U;
        if (facio_read_frame(state, &frame, 1U) != FA_OK || frame != expected)
            return 3;
        return 0;
    }
    return 4;
}

int main(void)
{
    facio_state state;
    facio_word limit;
    facio_result step;
    int turn;
    facio_init(&state);
    limit = 3U;
    if (facio_submit(&state, &limit, 1U) != FA_OK) return 1;
    if (run_to_frame(&state, 3U) != 0) return 2;
    for (turn = 0; turn < 10; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_HALT && step.used == 1U) break;
        if (step.status != FA_BUDGET) return 3;
    }
    if (turn == 10) return 4;
    facio_reset(&state);
    limit = 2U;
    if (facio_submit(&state, &limit, 1U) != FA_OK) return 5;
    if (run_to_frame(&state, 1U) != 0) return 6;
    return 0;
}
