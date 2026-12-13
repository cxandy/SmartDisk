#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "host_files.h"
static int calls,fail_mask;
static int injected_rename(const char *a,const char *b) {
    if(fail_mask & (1<<++calls)){errno=EIO;return -1;}
    return rename(a,b);
}
#define rename injected_rename
#include "../main/file_replace.h"
#undef rename
static void put(const char *path,const char *value){FILE *f=fopen(path,"wb");assert(f);fputs(value,f);assert(!fclose(f));}
static void check(const char *path,const char *value){char b[8]={0};FILE *f=fopen(path,"rb");assert(f);fread(b,1,7,f);fclose(f);assert(!strcmp(b,value));}
int main(void) {
    for(int scenario=0;scenario<4;scenario++) {
        unlink("source");unlink("target");unlink("backup");
        put("source","NEW");put("target","OLD");calls=0;
        fail_mask=scenario==1?2:scenario==2?4:scenario==3?12:0;
        bool retained=false;int rc=file_replace("source","target","backup",&retained);
        if(!scenario){assert(!rc&&!retained);check("target","NEW");}
        else {assert(rc==-1);check("source","NEW");check(scenario==3?"backup":"target","OLD");assert(retained==(scenario==3));}
    }
    unlink("source");unlink("target");unlink("backup");
    puts("SMB replace: success and backup/move/rollback faults PASS");return 0;
}
