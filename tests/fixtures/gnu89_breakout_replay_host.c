/* Test and verification fixture: bounded full-frame Breakout replay. */
#define FACIO_DECLARATIONS_ONLY
#include "breakout-generated.c"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    facio_state state;
    facio_result step;
    facio_word frame[74];
    facio_word direction;
    unsigned long requested;
    unsigned long budget_long;
    unsigned long total_used;
    unsigned long calls;
    unsigned long emitted;
    char *end;
    int index;
    if (argc != 3 || FA_INPUT_WORDS != 1U || FA_OUTPUT_WORDS != 74U)
        return 2;
    requested = strtoul(argv[1], &end, 10);
    if (*end != '\0' || requested == 0UL || requested > 600UL) return 2;
    budget_long = strtoul(argv[2], &end, 10);
    if (*end != '\0' || budget_long == 0UL || budget_long > UINT_MAX)
        return 2;
    facio_init(&state);
    direction = 0U;
    if (facio_submit(&state, &direction, 1U) != FA_OK) return 3;
    total_used = 0UL;
    emitted = 0UL;
    for (calls = 0UL; calls < 50000000UL && emitted < requested; ++calls) {
        step = facio_run(&state, (facio_word)budget_long);
        if (step.used > budget_long) return 4;
        total_used += step.used;
        if (step.status == FA_BUDGET || step.status == FA_YIELD)
            continue;
        if (step.status == FA_HALT) {
            facio_reset(&state);
            direction = 0U;
            if (facio_submit(&state, &direction, 1U) != FA_OK) return 5;
            continue;
        }
        if (step.status != FA_PRESENT ||
            facio_read_frame(&state, frame, 74U) != FA_OK)
            return 6;
        for (index = 0; index < 74; ++index)
            printf(index == 0 ? "%u" : " %u", frame[index]);
        putchar('\n');
        ++emitted;
        if (frame[21] != 0U) {
            facio_reset(&state);
            direction = 0U;
        } else {
            facio_word paddle_center;
            paddle_center = frame[16] + frame[18] / 2U;
            if (frame[11] + 512U < paddle_center)
                direction = 0xffffffffU;
            else if (frame[11] > paddle_center + 512U)
                direction = 1U;
            else direction = 0U;
        }
        if (facio_submit(&state, &direction, 1U) != FA_OK) return 7;
    }
    if (emitted != requested) return 8;
    fprintf(stderr, "frames=%lu used=%lu calls=%lu\n",
            emitted, total_used, calls);
    return 0;
}
