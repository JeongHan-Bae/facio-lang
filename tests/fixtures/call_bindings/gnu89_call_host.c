/* Test and verification fixture: replay reviewed call bindings in generated C. */
#define FACIO_DECLARATIONS_ONLY
#include UNIT

#include <string.h>

static int run(facio_word budget, facio_state *final_state, facio_word *used)
{
    facio_state state;
    unsigned frames = 0U;
    unsigned turn;
    *used = 0U;
    facio_init(&state);
    for (turn = 0U; turn < 1000000U; ++turn) {
        facio_result step = facio_run(&state, budget);
        if (step.used > budget) return 1;
        *used += step.used;
        if (step.status == FA_BUDGET) continue;
        if (step.status == FA_PRESENT) {
            facio_word value = 0U;
            if (facio_read_frame(&state, &value, 1U) != FA_OK || value != 7U)
                return 2;
            ++frames;
        } else if (step.status == FA_HALT) {
            if (frames != 1U) return 3;
            *final_state = state;
            return 0;
        } else return 4;
    }
    return 5;
}

int main(void)
{
    facio_state reference;
    facio_state one;
    facio_state seven;
    facio_word full_used, one_used, seven_used;
    if (run(1000000U, &reference, &full_used) != 0 ||
        run(1U, &one, &one_used) != 0 ||
        run(7U, &seven, &seven_used) != 0) return 1;
    if (full_used != one_used || full_used != seven_used ||
        memcmp(&reference, &one, sizeof(facio_state)) != 0 ||
        memcmp(&reference, &seven, sizeof(facio_state)) != 0) return 2;
    return 0;
}
