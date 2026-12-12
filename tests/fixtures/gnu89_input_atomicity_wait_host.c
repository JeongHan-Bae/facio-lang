/* Test and verification fixture: wait consumes one complete pinned input version. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-input-atomicity-wait.c"

#include <stdio.h>

static int frame(facio_state *state, facio_word expected)
{
    facio_result step;
    facio_word words[20];
    int dispatch, index;
    for (dispatch = 0; dispatch < 10000; ++dispatch) {
        step = facio_run(state, 10000U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT ||
            facio_read_frame(state, words, 20U) != FA_OK) return 2;
        for (index = 0; index < 20; ++index)
            if (words[index] != expected) return 3;
        return 0;
    }
    return 4;
}

static int scenario(unsigned int cut, int submit_before_wait,
                    int submit_during_copy)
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
    if (facio_submit(&state, first, 20U) != FA_OK) return 5;
    step = facio_run(&state, 10000U);
    if (step.status != FA_YIELD) return 6;
    if (submit_before_wait) {
        if (facio_submit(&state, second, 20U) != FA_OK) return 7;
    } else {
        step = facio_run(&state, 10000U);
        if (step.status != FA_WAIT_INPUT) return 8;
        if (facio_submit(&state, second, 20U) != FA_OK) return 9;
    }
    if (cut != 0U) {
        step = facio_run(&state, (facio_word)cut);
        if (step.status != FA_BUDGET || step.used != cut) return 10;
    }
    if (submit_during_copy &&
        facio_submit(&state, third, 20U) != FA_OK) return 11;
    error = frame(&state, 9U);
    if (error) return error;
    error = frame(&state, submit_during_copy ? 7U : 9U);
    if (error) return error;
    step = facio_run(&state, 10000U);
    if (step.status != FA_HALT) return 12;
    return 0;
}

int main(void)
{
    int error;
    error = scenario(0U, 1, 0);
    if (error) { fprintf(stderr, "immediate wait: %d\n", error); return error; }
    error = scenario(0U, 0, 0);
    if (error) { fprintf(stderr, "returned wait: %d\n", error); return error; }
    error = scenario(2U, 1, 1);
    if (error) { fprintf(stderr, "wait copy cut 2: %d\n", error); return error; }
    error = scenario(11U, 0, 1);
    if (error) { fprintf(stderr, "wait copy cut 11: %d\n", error); return error; }
    error = scenario(21U, 1, 1);
    if (error) { fprintf(stderr, "wait copy cut 21: %d\n", error); return error; }
    return 0;
}
