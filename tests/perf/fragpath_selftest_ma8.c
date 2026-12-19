#include "fragpath_ma8.h"
#include "mimir_alloc.h"
#include <stdlib.h>
int main(void){
    void *p[100]; void *big[10];
    ma8_frag_csv_header(stdout);
    if(ma8_frag_csv_sample(stdout,NULL,"empty",0)<0) return 1;
    for(int i=0;i<100;i++){ p[i]=mimir_malloc(64); if(!p[i]) return 2; }
    for(int i=0;i<10;i++){ big[i]=mimir_malloc(5000); if(!big[i]) return 3; }
    if(ma8_frag_csv_sample(stdout,NULL,"allocated",110)<0) return 4;
    for(int i=0;i<100;i+=2) mimir_free(p[i]);
    for(int i=0;i<10;i++) mimir_free(big[i]);
    if(ma8_frag_csv_sample(stdout,NULL,"half_freed",160)<0) return 5;
    for(int i=1;i<100;i+=2) mimir_free(p[i]);
    if(ma8_frag_csv_sample(stdout,NULL,"all_freed",210)<0) return 6;
    long r,h; if(ma8_frag_read_rss(&r,&h)!=0||r<=0) return 7;
    printf("fragpath_selftest: PASS rss_kb=%ld\n",r); return 0;
}
