/* Test and verification fixture. Define UNIT as generated probeK.c,
   MODE=0 start, 1 post-present,
   2 wait immediate, 3 after waiting. */
#define FACIO_DECLARATIONS_ONLY
#include UNIT
#include <stdio.h>
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static void fill(facio_word* a, unsigned v)
{
    unsigned k;
    for (k=0; k<20U; ++k) a[k] = v * 100U + k;
}
static int check_frame(facio_state* s, unsigned v)
{
    facio_word result[20];
    unsigned k;
    if (facio_read_frame(s,result,20U) != FA_OK) return 0;
    for (k=0; k<20U; ++k) if (result[k] != v*100U+k) return 0;
    return 1;
}
static int scenario(unsigned cut, unsigned update, unsigned slice)
{
    facio_state state;
    facio_result step;
    facio_word prior[20], pinned[20], replaced[20], latest[20], frame[20];
    unsigned k;
    fill(prior, 1U);
    fill(pinned, 3U);
    fill(replaced, 9U);
    fill(latest,update==0U?3U:7U);
    facio_init(&state);
    if (MODE != 0) {
        CHECK(facio_submit(&state,prior,20U)==FA_OK);
        step=facio_run(&state,10000U);
        if (MODE==1) {
            CHECK(step.status==FA_PRESENT);
            CHECK(check_frame(&state,1U));
        } else {
            CHECK(step.status==FA_YIELD);
            if (MODE==3) {
                CHECK(facio_run(&state,10000U).status==FA_WAIT_INPUT);
                step=facio_run(&state,10000U);
                CHECK(step.status==FA_WAIT_INPUT && step.used==0U);
            }
        }
    }
    CHECK(facio_submit(&state,pinned,20U)==FA_OK);
    step=facio_run(&state,cut);
    CHECK(step.status==FA_BUDGET && step.used==cut);
    CHECK(facio_submit(&state,replaced,19U)==FA_BAD_INPUT);
    CHECK(facio_submit(&state,NULL,20U)==FA_BAD_INPUT);
    if (update>=2U) CHECK(facio_submit(&state,replaced,20U)==FA_OK);
    CHECK(facio_submit(&state,latest,20U)==FA_OK);
    step=facio_run(&state,0U);
    CHECK(step.status==FA_BUDGET && step.used==0U);
    if (MODE==1) CHECK(check_frame(&state,1U));
    else CHECK(facio_read_frame(&state,frame,20U)==FA_NO_FRAME);
    for (k=0;k<1000U;++k){
        step=facio_run(&state,slice);
        if(step.status!=FA_BUDGET) break;
    }
    CHECK(step.status==FA_YIELD);
    for (k=0;k<1000U;++k){
        step=facio_run(&state,slice);
        if(step.status!=FA_BUDGET) break;
    }
    /* Should not return WAIT_INPUT: the first latch must not consume
       an input version submitted while that latch was already pinned. */
    CHECK(step.status==FA_PRESENT);
    CHECK(check_frame(&state,3U));
    for (k=0;k<1000U;++k){
        step=facio_run(&state,slice);
        if(step.status!=FA_BUDGET) break;
    }
    CHECK(step.status==FA_PRESENT);
    CHECK(check_frame(&state,update==0U?3U:7U));
    CHECK(facio_run(&state,10000U).status==FA_HALT);
    return 0;
}
int main(void)
{
    unsigned cut,update,index,n;
    unsigned budgets[3]={1U,7U,10000U};
    int error;
    n=0;
    for(cut=1U;cut<=21U;++cut){
        for(update=0;update<3U;++update){
            for(index=0;index<3U;++index){
                error=scenario(cut,update,budgets[index]);
                if(error){
                    fprintf(stderr,"FAIL mode=%u cut=%u update=%u budget=%u line=%d\n",
                     (unsigned)MODE,cut,update,budgets[index],error);
                    return 1;
                }
                ++n;
            }
        }
    }
    printf("PASS mode=%u scenarios=%u\n",(unsigned)MODE,n);
    return 0;
}
