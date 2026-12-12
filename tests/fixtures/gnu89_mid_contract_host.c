/* Test and verification fixture: replay public Mid IR inputs through generated GNU89. */
#define FACIO_DECLARATIONS_ONLY
#include "contract.c"

#include <string.h>

typedef struct {
    facio_word frames[3];
    unsigned frame_count;
    unsigned yields;
    unsigned waits;
    unsigned submitted;
    facio_word used;
    facio_state state;
} trace;

typedef struct {
    char submit_at;
    facio_word frames[3];
    unsigned frame_count;
    unsigned yields;
    unsigned waits;
} scenario;

static int replay(scenario expected, facio_word budget, trace *out)
{
    facio_state state;
    facio_word input = 3U;
    unsigned turn;
    memset(out, 0, sizeof(*out));
    facio_init(&state);
    if (facio_submit(&state, &input, 1U) != FA_OK) return 1;
    for (turn = 0U; turn < 10000000U; ++turn) {
        facio_result step = facio_run(&state, budget);
        char event = '?';
        if (step.used > budget) return 2;
        out->used += step.used;
        if (step.status == FA_BUDGET) continue;
        if (step.status == FA_HALT) break;
        if (step.status == FA_PRESENT) {
            facio_word frame = 0U;
            if (out->frame_count >= 3U ||
                facio_read_frame(&state, &frame, 1U) != FA_OK)
                return 3;
            out->frames[out->frame_count++] = frame;
            event = 'P';
        } else if (step.status == FA_YIELD) {
            ++out->yields;
            event = 'Y';
        } else if (step.status == FA_WAIT_INPUT) {
            ++out->waits;
            event = 'W';
        } else return 4;
        if (!out->submitted && event == expected.submit_at) {
            input = 9U;
            if (facio_submit(&state, &input, 1U) != FA_OK) return 5;
            out->submitted = 1U;
        }
    }
    if (turn == 10000000U || out->frame_count != expected.frame_count ||
        out->yields != expected.yields || out->waits != expected.waits ||
        out->submitted != (unsigned)(expected.submit_at != '-'))
        return 6;
    for (turn = 0U; turn < expected.frame_count; ++turn)
        if (out->frames[turn] != expected.frames[turn]) return 7;
    out->state = state;
    return 0;
}

static int compare_slices(scenario expected)
{
    trace full;
    trace one;
    trace seven;
    if (replay(expected, 1000000U, &full) != 0 ||
        replay(expected, 1U, &one) != 0 ||
        replay(expected, 7U, &seven) != 0)
        return 1;
    if (full.frame_count != one.frame_count ||
        full.frame_count != seven.frame_count ||
        full.used != one.used || full.used != seven.used ||
        memcmp(full.frames, one.frames, sizeof(full.frames)) != 0 ||
        memcmp(full.frames, seven.frames, sizeof(full.frames)) != 0 ||
        memcmp(&full.state, &one.state, sizeof(facio_state)) != 0 ||
        memcmp(&full.state, &seven.state, sizeof(facio_state)) != 0)
        return 2;
    return 0;
}

int main(int argc, char **argv)
{
    scenario expected;
    if (argc != 2) return 2;
    memset(&expected, 0, sizeof(expected));
    expected.submit_at = '-';
    if (strcmp(argv[1], "relay") == 0) {
        expected.frames[0] = 3U; expected.frames[1] = 9U;
        expected.frame_count = 2U;
    } else if (strcmp(argv[1], "twice") == 0) {
        expected.submit_at = 'P';
        expected.frames[0] = 3U; expected.frames[1] = 3U;
        expected.frames[2] = 9U; expected.frame_count = 3U;
    } else if (strcmp(argv[1], "resume") == 0) {
        expected.submit_at = 'Y';
        expected.frames[0] = 33U; expected.frames[1] = 39U;
        expected.frame_count = 2U; expected.yields = 1U;
    } else if (strcmp(argv[1], "private") == 0) {
        expected.submit_at = 'P';
        expected.frames[0] = 0U; expected.frames[1] = 39U;
        expected.frame_count = 2U;
    } else if (strcmp(argv[1], "pairs") == 0 ||
               strcmp(argv[1], "inferred") == 0) {
        expected.submit_at = 'Y';
        expected.frames[0] = 34U; expected.frames[1] = 56U;
        expected.frame_count = 2U; expected.yields = 2U;
    } else if (strcmp(argv[1], "wait") == 0) {
        expected.submit_at = 'Y';
        expected.frames[0] = 39U;
        expected.frame_count = 1U; expected.yields = 1U;
        if (compare_slices(expected) != 0) return 3;
        expected.submit_at = 'W'; expected.waits = 1U;
    } else return 4;
    return compare_slices(expected);
}
