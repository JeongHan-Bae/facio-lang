/* Test and verification fixture: zero-width roots and input version boundary. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-empty-roots.c"

int main(void)
{
    facio_state state;
    facio_result step;
    facio_word *const none = (facio_word *)0;
    const size_t version = sizeof(state.cells) / sizeof(state.cells[0]) - 18U + 5U;
    facio_init(&state);
    if (FA_INPUT_WORDS != 0U || FA_OUTPUT_WORDS != 0U) return 1;
    if (facio_read_frame(&state, none, 0U) != FA_NO_FRAME) return 2;
    if (facio_submit(&state, none, 0U) != FA_OK) return 3;
    if (facio_submit(&state, none, 1U) != FA_BAD_INPUT) return 4;
    step = facio_run(&state, 0U);
    if (step.status != FA_BUDGET || step.used != 0U) return 5;
    step = facio_run(&state, 1U);
    if (step.status != FA_PRESENT || step.used != 1U) return 6;
    if (facio_read_frame(&state, none, 0U) != FA_OK) return 7;
    if (facio_read_frame(&state, none, 1U) != FA_BAD_OUTPUT) return 8;
    step = facio_run(&state, 1U);
    if (step.status != FA_HALT || step.used != 1U) return 9;
    if (facio_submit(&state, none, 1U) != FA_BAD_INPUT) return 10;
    if (facio_submit(&state, none, 0U) != FA_HALT) return 11;
    facio_reset(&state);
    state.cells[version] = UINT_MAX; /* Test-only boundary injection. */
    if (facio_submit(&state, none, 0U) != FA_LIMIT ||
        state.cells[version] != UINT_MAX)
        return 12;
    facio_reset(&state);
    if (state.cells[version] != 0U ||
        facio_read_frame(&state, none, 0U) != FA_NO_FRAME)
        return 13;
    return 0;
}
