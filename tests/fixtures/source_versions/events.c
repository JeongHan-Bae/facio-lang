/* Test and verification fixture: GNU89 host for eight scalar-I/O programs. */
#include UNIT
#include <stdio.h>

int main(void)
{
    unsigned raw, budget;
    while (scanf("%u %u", &raw, &budget) == 2) {
        facio_state s;
        unsigned turns = 0;
        facio_init(&s);
        if (FA_INPUT_WORDS != 1U || facio_submit(&s, &raw, 1U) != FA_OK) return 1;
        for (;;) {
            facio_result r = facio_run(&s, budget);
            if (++turns > 100000U || r.used > budget) return 2;
            if (r.status == FA_BUDGET) continue;
            if (r.status == FA_YIELD) {
                printf("Y ");
                continue;
            }
            if (r.status == FA_PRESENT) {
                facio_word x;
                if (facio_read_frame(&s, &x, 1U) != FA_OK) return 3;
                printf("P %u ", (unsigned)x);
                continue;
            }
            if (r.status == FA_TRAP) {
                facio_fault f = facio_last_fault(&s);
                facio_fault again;
                if (facio_run(&s, 1U).status != FA_TRAP) return 4;
                again = facio_last_fault(&s);
                if (again.reason != f.reason || again.begin != f.begin || again.end != f.end) return 5;
                printf("T %u %lu %lu\n", (unsigned)f.reason,
                       (unsigned long)f.begin, (unsigned long)f.end);
                break;
            }
            if (r.status != FA_HALT) return 6;
            puts("H");
            break;
        }
    }
    return 0;
}
