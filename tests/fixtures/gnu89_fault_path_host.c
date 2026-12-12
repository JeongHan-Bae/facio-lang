/* Test and verification fixture: active source call chain at a nested fault. */
#define FACIO_DECLARATIONS_ONLY
#include "gnu89-fault-path.c"
#include <stdio.h>

static int check_route(facio_word route, facio_word budget, size_t *call_site)
{
    facio_state state;
    facio_result step;
    facio_fault fault;
    facio_word input;
    int turn;
    facio_init(&state);
    input = route;
    if (facio_submit(&state, &input, 1U) != FA_OK) return 1;
    for (turn = 0; turn < 100; ++turn) {
        step = facio_run(&state, budget);
        if (step.status == FA_BUDGET) continue;
        if (step.status != FA_TRAP || step.used > budget) {
            fprintf(stderr, "unexpected status=%d used=%u turn=%d\n",
                    (int)step.status, step.used, turn);
            return 2;
        }
        fault = facio_last_fault(&state);
        if (fault.reason != FA_FAULT_ARRAY_BOUNDS || fault.depth != 3U)
            return 3;
        if (fault.frames[0].procedure_id != UINT_MAX ||
            fault.frames[1].procedure_id != (route ? 1U : 2U) ||
            fault.frames[2].procedure_id != 0U ||
            fault.frames[1].call_begin == fault.frames[1].call_end ||
            fault.frames[2].call_begin == fault.frames[2].call_end)
            return 4;
        *call_site = fault.frames[1].call_begin;
        if (facio_run(&state, budget).status != FA_TRAP) return 5;
        return 0;
    }
    return 6;
}

int main(void)
{
    size_t a_site;
    size_t b_site;
    facio_word budgets[3];
    unsigned index;
    int result;
    budgets[0] = 1U; budgets[1] = 7U; budgets[2] = 1000000U;
    for (index = 0U; index < 3U; ++index) {
        result = check_route(1U, budgets[index], &a_site);
        if (result != 0) { fprintf(stderr, "route A: %d\n", result); return 1; }
        result = check_route(0U, budgets[index], &b_site);
        if (result != 0) { fprintf(stderr, "route B: %d\n", result); return 2; }
        if (a_site == b_site) return 3;
    }
    return 0;
}
