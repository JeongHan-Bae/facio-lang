/* Test and verification fixture: generated into binding across yield and budget resume. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-into.c"

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word frame;
    int turn;
    int yields;
    facio_init(&state);
    yields = 0;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.used != 1U) return 1;
        if (step.status == FA_YIELD) {
            yields += 1;
            if (facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME)
                return 2;
        }
        if (step.status == FA_PRESENT) {
            if (facio_read_frame(&state, &frame, 1U) != FA_OK ||
                frame != 11U || yields != 2)
                return 3;
            return 0;
        }
        if (step.status != FA_BUDGET && step.status != FA_YIELD)
            return 4;
    }
    return 5;
}
