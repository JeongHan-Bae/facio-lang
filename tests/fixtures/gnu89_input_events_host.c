/* Test and verification fixture: input versions, publication, yield and wait. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-input-events.c"

static facio_result next_event(facio_state *state)
{
    facio_result result;
    int turn;
    for (turn = 0; turn < 100; ++turn) {
        result = facio_run(state, 1U);
        if (result.status != FA_BUDGET) return result;
    }
    result.status = FA_TRAP;
    result.used = 0U;
    return result;
}

int main(void)
{
    facio_state state;
    facio_result event;
    facio_word request;
    facio_word frame;
    facio_init(&state);
    request = 1U;
    if (facio_submit(&state, &request, 1U) != FA_OK) return 1;
    event = next_event(&state);
    if (event.status != FA_PRESENT || event.used != 1U ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 1U)
        return 2;
    request = 2U;
    if (facio_submit(&state, &request, 1U) != FA_OK) return 3;
    event = next_event(&state);
    if (event.status != FA_YIELD || event.used != 1U ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 1U)
        return 4;
    request = 3U;
    if (facio_submit(&state, &request, 1U) != FA_OK) return 5;
    event = next_event(&state);
    if (event.status != FA_PRESENT || event.used != 1U ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 2U)
        return 6;
    event = next_event(&state);
    if (event.status != FA_WAIT_INPUT || event.used != 1U) return 7;
    event = facio_run(&state, 1U);
    if (event.status != FA_WAIT_INPUT || event.used != 0U) return 8;
    request = 4U;
    if (facio_submit(&state, &request, 1U) != FA_OK) return 9;
    event = facio_run(&state, 0U);
    if (event.status != FA_BUDGET || event.used != 0U) return 10;
    event = next_event(&state);
    if (event.status != FA_PRESENT || event.used != 1U ||
        facio_read_frame(&state, &frame, 1U) != FA_OK || frame != 4U)
        return 11;
    event = next_event(&state);
    if (event.status != FA_HALT || event.used != 1U) return 12;
    return 0;
}
