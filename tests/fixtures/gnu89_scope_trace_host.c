/* Test and verification fixture: real source-to-GNU89 scope and resume trace. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-scope-trace.c"
#include <stdio.h>

static int play(facio_word budget)
{
    facio_state state;
    facio_result step;
    facio_word frame;
    facio_word total;
    int events;
    int turn;
    facio_init(&state);
    total = 0U;
    events = 0;
    if (facio_run(&state, 0U).status != FA_BUDGET) return 1;
    for (turn = 0; turn < 1000; ++turn) {
        step = facio_run(&state, budget);
        if (step.used > budget) return 2;
        total += step.used;
        if (step.status == FA_BUDGET) continue;
        if (events == 6) {
            if (step.status != FA_HALT || step.used == 0U) return 3;
            if (facio_run(&state, 1U).status != FA_HALT) return 4;
            return total != 0U ? 0 : 5;
        }
        if (events % 3 < 2) {
            if (step.status != FA_YIELD) return 6;
            if (events == 0 &&
                facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME)
                return 7;
        } else {
            if (step.status != FA_PRESENT) return 8;
            if (facio_read_frame(&state, &frame, 1U) != FA_OK ||
                frame != (events == 2 ? 4U : 8U))
                return 9;
        }
        ++events;
    }
    return 10;
}

int main(void)
{
    int result;
    result = play(1U);
    if (result != 0) { fprintf(stderr, "sliced: %d\n", result); return 1; }
    result = play(1000U);
    if (result != 0) { fprintf(stderr, "large: %d\n", result); return 2; }
    return 0;
}
