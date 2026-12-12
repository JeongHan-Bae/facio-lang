/* Test and verification fixture: complete generated GNU89 host event script. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-host-contract.c"

static facio_result next_event(facio_state *state, facio_word budget)
{
    facio_result step;
    int turn;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(state, budget);
        if (step.status != FA_BUDGET) return step;
    }
    step.status = FA_TRAP;
    step.used = 0U;
    return step;
}

static int play(facio_word budget)
{
    facio_state state;
    facio_result step;
    facio_fault fault;
    facio_word sample;
    facio_word frame;
    facio_word old_frame;
    facio_init(&state);
    sample = 3U;
    if (facio_submit(&state, &sample, 1U) != FA_OK) return 1;
    step = facio_run(&state, 0U);
    if (step.status != FA_BUDGET || step.used != 0U) return 2;
    step = next_event(&state, budget);
    if (step.status != FA_YIELD || step.used > budget ||
        facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME)
        return 3;
    sample = 5U;
    if (facio_submit(&state, &sample, 1U) != FA_OK) return 4;
    step = next_event(&state, budget);
    if (step.status != FA_PRESENT || step.used > budget ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 6U)
        return 5;
    old_frame = frame;
    sample = 7U;
    if (facio_submit(&state, &sample, 1U) != FA_OK) return 6;
    step = next_event(&state, budget);
    if (step.status != FA_WAIT_INPUT || step.used > budget) return 7;
    step = facio_run(&state, budget);
    if (step.status != FA_WAIT_INPUT || step.used != 0U) return 8;
    sample = 4U;
    if (facio_submit(&state, &sample, 1U) != FA_OK) return 9;
    step = next_event(&state, budget);
    if (step.status != FA_PRESENT || step.used > budget ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 11U)
        return 10;
    step = next_event(&state, budget);
    if (step.status != FA_HALT || step.used > budget) return 11;
    if (facio_run(&state, 0U).status != FA_HALT ||
        facio_submit(&state, &sample, 1U) != FA_HALT)
        return 12;
    facio_reset(&state);
    if (old_frame != 6U ||
        facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME)
        return 13;
    sample = 0U;
    if (facio_submit(&state, &sample, 1U) != FA_OK) return 14;
    step = next_event(&state, budget);
    fault = facio_last_fault(&state);
    if (step.status != FA_TRAP || fault.reason != FA_FAULT_EXPLICIT ||
        fault.end <= fault.begin || fault.depth != 1U ||
        facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME)
        return 15;
    if (facio_run(&state, budget).used != 0U ||
        facio_submit(&state, &sample, 1U) != FA_TRAP)
        return 16;
    facio_reset(&state);
    sample = 2U;
    if (facio_submit(&state, &sample, 1U) != FA_OK ||
        next_event(&state, budget).status != FA_YIELD ||
        next_event(&state, budget).status != FA_PRESENT)
        return 17;
    if (facio_submit(&state, &sample, 1U) != FA_OK ||
        next_event(&state, budget).status != FA_WAIT_INPUT)
        return 18;
    if (facio_submit(&state, &sample, 1U) != FA_OK ||
        next_event(&state, budget).status != FA_PRESENT ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 4U)
        return 19;
    return 0;
}

int main(void)
{
    if (play(1U) != 0) return 1;
    if (play(1000U) != 0) return 2;
    return 0;
}
