/* Test and verification fixture: typed record constant and flat published frame. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-record.c"

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word frame[2];
    int turn;
    facio_init(&state);
    for (turn = 0; turn < 20; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT) return 1;
        if (facio_read_frame(&state, frame, 2U) != FA_OK ||
            frame[0] != 2U || frame[1] != 1U)
            return 2;
        facio_reset(&state);
        if (facio_read_frame(&state, frame, 2U) != FA_NO_FRAME)
            return 3;
        return 0;
    }
    return 4;
}
