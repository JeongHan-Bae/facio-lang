/* Test and verification fixture: checked constant paths across GNU89 budgets. */
#define FACIO_DECLARATIONS_ONLY
#include FACIO_TEST_ARTIFACT

static int check(facio_word input, int valid, facio_word expected)
{
    facio_state state;
    facio_result step;
    facio_fault fault;
    facio_word frame;
    int turn;
    facio_init(&state);
    if (facio_submit(&state, &input, 1U) != FA_OK) return 1;
    for (turn = 0; turn < 10000; ++turn) {
        step = facio_run(&state, 1U);
        if (step.status == FA_BUDGET) continue;
        if (valid) {
            if (step.status != FA_PRESENT ||
                facio_read_frame(&state, &frame, 1U) != FA_OK ||
                frame != expected) return 2;
            step = facio_run(&state, 10000U);
            if (step.status != FA_HALT) return 3;
        } else {
            if (step.status != FA_TRAP ||
                facio_read_frame(&state, &frame, 1U) != FA_NO_FRAME)
                return 4;
            fault = facio_last_fault(&state);
            if (fault.reason != FA_FAULT_ARRAY_BOUNDS ||
                fault.end <= fault.begin) return 5;
        }
        return 0;
    }
    return 6;
}

int main(void)
{
#ifdef FACIO_TEST_SCALAR
    if (check((facio_word)-1, 1, 22U) != 0 ||
        check(0U, 1, 22U) != 0 ||
        check(1U, 1, 22U) != 0 ||
        check(2U, 1, 22U) != 0) return 1;
#else
    if (check((facio_word)-1, 0, 0U) != 0 ||
        check(0U, 1, 11U) != 0 ||
        check(1U, 1, 22U) != 0 ||
        check(2U, 0, 0U) != 0) return 1;
#endif
    return 0;
}
