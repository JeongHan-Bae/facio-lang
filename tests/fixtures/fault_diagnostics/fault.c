/* Test and verification fixture: read generated GNU89 fault and call frames. */
#include UNIT
#include <stdio.h>
int main(void){
 unsigned budgets[3]={1,7,1000000}; int j;
 for(j=0;j<6;++j){
    facio_state s; unsigned route=(unsigned)(j%2), budget=budgets[j/2], n=0, y=0; facio_init(&s);
    if(facio_submit(&s,&route,1U)!=FA_OK)return 3;
    for(;;){
        facio_result r=facio_run(&s,budget);
        if(++n>100000||r.used>budget)return 1;
        if(r.status==FA_YIELD){y++;continue;}
        if(r.status==FA_BUDGET)continue;
        if(r.status==FA_TRAP){
            facio_fault f=facio_last_fault(&s);
            if(f.reason!=FA_FAULT_ARRAY_BOUNDS||f.depth!=3U||f.frames[0].procedure_id!=UINT_MAX||facio_run(&s,budget).status!=FA_TRAP)return 4;
            printf("gnu89 %u %u %u %lu %lu %u %lu %lu %u %lu %lu\n",route,budget,y,(unsigned long)f.begin,(unsigned long)f.end,f.frames[1].procedure_id,(unsigned long)f.frames[1].call_begin,(unsigned long)f.frames[1].call_end,f.frames[2].procedure_id,(unsigned long)f.frames[2].call_begin,(unsigned long)f.frames[2].call_end);
            break;
        }
        return 5;
    }
 }
 return 0;
}
