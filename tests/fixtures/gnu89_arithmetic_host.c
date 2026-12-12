/* Test and verification fixture: signed arithmetic and modulo-2^32 results. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-arithmetic.c"

static int check(facio_word input, const facio_word expected[8])
{
    facio_state state;
    facio_result step;
    facio_word frame[8];
    int turn;
    int index;
    facio_init(&state);
    if (facio_submit(&state, &input, 1U) != FA_OK) return 1;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_PRESENT || step.used != 1U) return 2;
        if (facio_read_frame(&state, frame, 8U) != FA_OK) return 3;
        for (index = 0; index < 8; ++index)
            if (frame[index] != expected[index]) return 4 + index;
        return 0;
    }
    return 12;
}

int main(void)
{
    const facio_word minimum[8] = {
        0x80000001U, 0x7fffffffU, 0x80000000U, 0x80000000U,
        0xfffffffeU, 0x80000000U, 1U, 0U
    };
    const facio_word minus_seven[8] = {
        0xfffffffaU, 0xfffffff8U, 0xffffffebU, 7U,
        0xffffffffU, 7U, 1U, 0U
    };
    const facio_word zero[8] = {
        1U, 0xffffffffU, 0U, 0U, 0U, 0U, 0U, 1U
    };
    const facio_word maximum[8] = {
        0x80000000U, 0x7ffffffeU, 0x7ffffffdU, 0x80000001U,
        1U, 0x80000001U, 0U, 0U
    };
    if (check(0x80000000U, minimum) != 0) return 1;
    if (check(0xfffffff9U, minus_seven) != 0) return 2;
    if (check(0U, zero) != 0) return 3;
    if (check(0x7fffffffU, maximum) != 0) return 4;
    return 0;
}
