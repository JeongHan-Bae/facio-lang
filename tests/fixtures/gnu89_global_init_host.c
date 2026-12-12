/* Test and verification fixture: materialized mutable global initializer. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-global-init.c"

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word frame;
    int turn;
    facio_init(&state);
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT) return 1;
        if (facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 5U)
            return 2;
        return 0;
    }
    return 3;
}
