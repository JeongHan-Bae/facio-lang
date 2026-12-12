/* Test and verification fixture: complete fixed-array publication from generated C. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-aggregate.c"

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word frame[3];
    int turn;
    facio_init(&state);
    frame[0] = 99U;
    frame[1] = 99U;
    frame[2] = 99U;
    if (facio_read_frame(&state, frame, 3U) != FA_NO_FRAME ||
        frame[0] != 99U) return 1;
    for (turn = 0; turn < 10; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT) return 2;
        if (facio_read_frame(&state, frame, 3U) != FA_OK ||
            frame[0] != 1U || frame[1] != 2U || frame[2] != 3U)
            return 3;
        return 0;
    }
    return 4;
}
