/* Test and verification fixture: budgeted aggregate copy and atomic publication. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-large-copy.c"
#include <stdio.h>

static int play(facio_word budget, facio_word *total_used)
{
    facio_state state;
    facio_result step;
    facio_word input[20];
    facio_word frame[20];
    facio_word old_frame[20];
    int turn;
    int index;
    int publishes;
    facio_init(&state);
    for (index = 0; index < 20; ++index) input[index] = (facio_word)(index + 11);
    if (facio_submit(&state, input, 20U) != FA_OK) return 1;
    *total_used = 0U;
    publishes = 0;
    for (turn = 0; turn < 1000; ++turn) {
        step = facio_run(&state, budget);
        if (step.used > budget) return 2;
        *total_used += step.used;
        if (step.status == FA_BUDGET) {
            if (publishes == 0 &&
                facio_read_frame(&state, frame, 20U) != FA_NO_FRAME)
                return 3;
            if (publishes == 1) {
                if (facio_read_frame(&state, frame, 20U) != FA_OK)
                    return 10;
                for (index = 0; index < 20; ++index)
                    if (frame[index] != input[index]) return 11;
            }
            continue;
        }
        if (step.status == FA_PRESENT) {
            ++publishes;
            if (publishes > 2 ||
                facio_read_frame(&state, frame, 20U) != FA_OK)
                return 4;
            for (index = 0; index < 20; ++index)
                if (frame[index] != input[index] +
                    (index == 0 && publishes == 2 ? 1U : 0U)) return 5;
            if (publishes == 1)
                for (index = 0; index < 20; ++index)
                    old_frame[index] = frame[index];
            continue;
        }
        if (step.status != FA_HALT || publishes != 2) return 6;
        facio_reset(&state);
        if (facio_read_frame(&state, frame, 20U) != FA_NO_FRAME) return 7;
        for (index = 0; index < 20; ++index)
            if (old_frame[index] != input[index]) return 8;
        return 0;
    }
    return 9;
}

int main(void)
{
    facio_word sliced;
    facio_word large;
    int result;
    result = play(1U, &sliced);
    if (result != 0) { fprintf(stderr, "sliced: %d\n", result); return 1; }
    result = play(1000U, &large);
    if (result != 0) { fprintf(stderr, "large: %d\n", result); return 2; }
    return sliced == large && sliced > 80U ? 0 : 3;
}
