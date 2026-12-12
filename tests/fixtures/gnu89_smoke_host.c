/* Test and verification fixture: compile the generated C separately and link a host. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-smoke.c"

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word frame;
    facio_fault fault;
    facio_init(&state);
    frame = 99U;
    if (facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME || frame != 99U)
        return 1;
    step = facio_run(&state, 0U);
    if (step.status != FA_BUDGET || step.used != 0U) return 2;
    step = facio_run(&state, 1U);
    if (step.status != FA_BUDGET || step.used != 1U) return 3;
    if (facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME) return 4;
    step = facio_run(&state, 1U);
    if (step.status != FA_PRESENT || step.used != 1U) return 5;
    if (facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 7U)
        return 6;
    step = facio_run(&state, 1U);
    if (step.status != FA_HALT || step.used != 1U) return 7;
    step = facio_run(&state, 1U);
    if (step.status != FA_HALT || step.used != 0U) return 8;
    if (facio_submit(&state, (const facio_word *)0, 0U) != FA_HALT)
        return 9;
    fault = facio_last_fault(&state);
    if (fault.reason != FA_FAULT_NONE) return 10;
    facio_reset(&state);
    if (facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME) return 11;
    return 0;
}
