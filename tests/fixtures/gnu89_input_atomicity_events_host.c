/* Test and verification fixture: publication resumes with complete input versions. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-input-atomicity-events.c"

#include <stdio.h>

static int complete_frame(facio_state *state, facio_word expected,
                          facio_word budget)
{
    facio_result step;
    facio_word frame[20];
    int dispatch, index;
    for (dispatch = 0; dispatch < 10000; ++dispatch) {
        step = facio_run(state, budget);
        if (step.status == FA_BUDGET) continue;
        if (step.status == FA_WAIT_INPUT) {
            fprintf(stderr, "unexpected wait before frame %u\n", expected);
            return 2;
        }
        if (step.status != FA_PRESENT ||
            facio_read_frame(state, frame, 20U) != FA_OK) return 3;
        for (index = 0; index < 20; ++index)
            if (frame[index] != expected) return 4;
        return 0;
    }
    return 5;
}

static int scenario(unsigned int slice, int updated_during_latch)
{
    facio_state state;
    facio_result step;
    facio_word first[20], second[20], third[20];
    int index, error;
    facio_init(&state);
    for (index = 0; index < 20; ++index) {
        first[index] = 3U;
        second[index] = 9U;
        third[index] = 7U;
    }
    if (facio_submit(&state, first, 20U) != FA_OK) return 6;
    error = complete_frame(&state, 3U, 10000U);
    if (error) return error;
    if (facio_submit(&state, second, 20U) != FA_OK) return 7;
    if (updated_during_latch) {
        step = facio_run(&state, (facio_word)slice);
        if (step.status != FA_BUDGET || step.used != slice) return 8;
        if (facio_submit(&state, third, 20U) != FA_OK) return 9;
    }
    error = complete_frame(&state, 9U, 10000U);
    if (error) return error;
    error = complete_frame(&state,
                           updated_during_latch ? 7U : 9U, 10000U);
    if (error) return error;
    step = facio_run(&state, 10000U);
    if (step.status != FA_HALT) return 10;
    return 0;
}

int main(void)
{
    int error;
    error = scenario(2U, 1);
    if (error) { fprintf(stderr, "post-publication cut 2: %d\n", error); return error; }
    error = scenario(11U, 1);
    if (error) { fprintf(stderr, "post-publication cut 11: %d\n", error); return error; }
    error = scenario(21U, 1);
    if (error) { fprintf(stderr, "post-publication cut 21: %d\n", error); return error; }
    error = scenario(0U, 0);
    if (error) { fprintf(stderr, "no intervening update: %d\n", error); return error; }
    return 0;
}
