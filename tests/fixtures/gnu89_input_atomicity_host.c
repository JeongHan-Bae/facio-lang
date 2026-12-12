/* Test and verification fixture: a budget cut cannot tear a complete input version. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-input-atomicity.c"

#include <stdio.h>

static int scenario(unsigned int slice, int submit_again)
{
    facio_state state;
    facio_result step;
    facio_word first[20], second[20], frame[20];
    int index, bad;
    facio_init(&state);
    for (index = 0; index < 20; ++index) {
        first[index] = 3U;
        second[index] = 9U;
    }
    if (facio_submit(&state, first, 20U) != FA_OK) return 2;
    step = facio_run(&state, (facio_word)slice);
    if (step.status != FA_BUDGET || step.used != slice) return 3;
    if (submit_again && facio_submit(&state, second, 20U) != FA_OK) return 4;
    step = facio_run(&state, 10000U);
    if (step.status != FA_PRESENT ||
        facio_read_frame(&state, frame, 20U) != FA_OK) return 5;
    bad = 0;
    for (index = 0; index < 20; ++index)
        if (frame[index] != 3U) bad = 1;
    if (bad)
        fprintf(stderr, "input tear: slice=%u submit_again=%d\n",
                slice, submit_again);
    return bad;
}

int main(void)
{
    int result;
    result = scenario(2U, 0);
    result |= scenario(2U, 1);
    result |= scenario(11U, 1);
    result |= scenario(21U, 1);
    return result;
}
